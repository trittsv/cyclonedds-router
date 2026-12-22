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

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/process.h"

#include "TestTypes.h"
#include "TestTypesNoTypeInfo.h"
#include "test_common.h"

#define POLL_INTERVAL DDS_MSECS (5)
#define LONG_KEY_FORMAT "a key that does not fit in a key hash %u"

char *test_domain_config (uint32_t wire_domain)
{
  char *config;
  (void) ddsrt_asprintf (&config,
    "<CycloneDDS><Domain>"
      "<General>"
        "<Interfaces><NetworkInterface address=\"127.0.0.1\"/></Interfaces>"
        "<AllowMulticast>false</AllowMulticast>"
      "</General>"
      "<Discovery>"
        "<ExternalDomainId>%u</ExternalDomainId>"
        "<Tag>router_test_%d</Tag>"
        "<ParticipantIndex>auto</ParticipantIndex>"
        "<Peers><Peer address=\"127.0.0.1\"/></Peers>"
      "</Discovery>"
    "</Domain></CycloneDDS>", wire_domain, (int) ddsrt_getpid ());
  return config;
}

dds_entity_t test_create_participant (uint32_t wire_domain)
{
  static dds_domainid_t next_domain_id = 1;
  const dds_domainid_t domain_id = next_domain_id++;
  char *config = test_domain_config (wire_domain);
  const dds_entity_t dom = dds_create_domain (domain_id, config);
  ddsrt_free (config);
  CU_ASSERT_GT_FATAL (dom, 0);
  const dds_entity_t pp = dds_create_participant (domain_id, NULL, NULL);
  CU_ASSERT_GT_FATAL (pp, 0);
  return pp;
}

void test_fini (void)
{
  const dds_return_t rc = dds_delete (DDS_CYCLONEDDS_HANDLE);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

bool test_wait_until (test_condition_t condition, void *arg, dds_duration_t timeout)
{
  const dds_time_t tend = dds_time () + timeout;
  while (!condition (arg))
  {
    if (dds_time () >= tend)
      return false;
    dds_sleepfor (POLL_INTERVAL);
  }
  return true;
}

struct matched_arg {
  dds_entity_t endpoint;
  dds_return_t n;
};

static bool is_matched (void *varg)
{
  const struct matched_arg *arg = varg;
  dds_return_t n = dds_get_matched_subscriptions (arg->endpoint, NULL, 0);
  if (n == DDS_RETCODE_ILLEGAL_OPERATION) /* not a writer */
    n = dds_get_matched_publications (arg->endpoint, NULL, 0);
  CU_ASSERT_GEQ_FATAL (n, 0);
  return n == arg->n;
}

void test_wait_matched (dds_entity_t endpoint, uint32_t n)
{
  struct matched_arg arg = { .endpoint = endpoint, .n = (dds_return_t) n };
  const bool matched = test_wait_until (is_matched, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (matched);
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

void test_wait_writer_lost (dds_entity_t rd, uint32_t total, uint32_t current)
{
  struct lost_arg arg = { .rd = rd, .total = total, .current = current };
  const bool ok = test_wait_until (is_lost, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (ok);
}

static dds_return_t RouterTest_Keyed_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTest_Keyed sample;
  sample.id = key;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTest_Keyed_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTest_Keyed *s = sample;
  *key = s->id;
  *value = s->value;
}

static dds_return_t RouterTest_Keyless_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTest_Keyless sample;
  (void) key;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTest_Keyless_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTest_Keyless *s = sample;
  *key = 0;
  *value = s->value;
}

static dds_return_t RouterTest_LongKey_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTest_LongKey sample;
  char name[64];
  (void) snprintf (name, sizeof (name), LONG_KEY_FORMAT, key);
  sample.name = name;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTest_LongKey_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTest_LongKey *s = sample;
  if (sscanf (s->name, LONG_KEY_FORMAT, key) != 1)
    *key = UINT32_MAX;
  *value = s->value;
}

static dds_return_t RouterTestNoTypeInfo_Keyed_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTestNoTypeInfo_Keyed sample;
  sample.id = key;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTestNoTypeInfo_Keyed_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTestNoTypeInfo_Keyed *s = sample;
  *key = s->id;
  *value = s->value;
}

static dds_return_t RouterTestNoTypeInfo_Keyless_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTestNoTypeInfo_Keyless sample;
  (void) key;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTestNoTypeInfo_Keyless_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTestNoTypeInfo_Keyless *s = sample;
  *key = 0;
  *value = s->value;
}

static dds_return_t RouterTestNoTypeInfo_LongKey_apply (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  RouterTestNoTypeInfo_LongKey sample;
  char name[64];
  (void) snprintf (name, sizeof (name), LONG_KEY_FORMAT, key);
  sample.name = name;
  sample.value = value;
  return operation (wr, &sample);
}

static void RouterTestNoTypeInfo_LongKey_get (const void *sample, uint32_t *key, int32_t *value)
{
  const RouterTestNoTypeInfo_LongKey *s = sample;
  if (sscanf (s->name, LONG_KEY_FORMAT, key) != 1)
    *key = UINT32_MAX;
  *value = s->value;
}

const struct test_type test_types[] = {
  { "RouterTest::Keyed", &RouterTest_Keyed_desc, true, true, RouterTest_Keyed_apply, RouterTest_Keyed_get },
  { "RouterTest::Keyless", &RouterTest_Keyless_desc, false, true, RouterTest_Keyless_apply, RouterTest_Keyless_get },
  { "RouterTest::LongKey", &RouterTest_LongKey_desc, true, true, RouterTest_LongKey_apply, RouterTest_LongKey_get },
  { "RouterTestNoTypeInfo::Keyed", &RouterTestNoTypeInfo_Keyed_desc, true, false, RouterTestNoTypeInfo_Keyed_apply, RouterTestNoTypeInfo_Keyed_get },
  { "RouterTestNoTypeInfo::Keyless", &RouterTestNoTypeInfo_Keyless_desc, false, false, RouterTestNoTypeInfo_Keyless_apply, RouterTestNoTypeInfo_Keyless_get },
  { "RouterTestNoTypeInfo::LongKey", &RouterTestNoTypeInfo_LongKey_desc, true, false, RouterTestNoTypeInfo_LongKey_apply, RouterTestNoTypeInfo_LongKey_get }
};
const size_t test_types_count = sizeof (test_types) / sizeof (test_types[0]);

dds_qos_t *test_create_qos (void)
{
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, DDS_RELIABILITY_RELIABLE, DDS_SECS (10));
  dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
  dds_qset_durability (qos, DDS_DURABILITY_TRANSIENT_LOCAL);
  dds_qset_writer_data_lifecycle (qos, false);
  return qos;
}

static dds_entity_t create_endpoint (dds_entity_t (*create) (dds_entity_t, dds_entity_t, const dds_qos_t *, const dds_listener_t *),
  dds_entity_t pp, const struct test_type *type, const char *topic_name, const char *partition)
{
  dds_qos_t *qos = test_create_qos ();
  if (partition)
    dds_qset_partition1 (qos, partition);
  const dds_entity_t tp = dds_create_topic (pp, type->desc, topic_name, NULL, NULL);
  CU_ASSERT_GT_FATAL (tp, 0);
  const dds_entity_t ep = create (pp, tp, qos, NULL);
  CU_ASSERT_GT_FATAL (ep, 0);
  dds_delete_qos (qos);
  return ep;
}

dds_entity_t test_create_writer (dds_entity_t pp, const struct test_type *type, const char *topic_name, const char *partition)
{
  return create_endpoint (dds_create_writer, pp, type, topic_name, partition);
}

dds_entity_t test_create_reader (dds_entity_t pp, const struct test_type *type, const char *topic_name, const char *partition)
{
  return create_endpoint (dds_create_reader, pp, type, topic_name, partition);
}

struct trace {
  dds_entity_t rd;
  const struct test_type *type;
  const char *expected;
  size_t len;
  char str[4096];
};

static void trace_append (struct trace *trace, const char *str)
{
  const size_t n = strlen (str);
  CU_ASSERT_FATAL (trace->len + n < sizeof (trace->str));
  memcpy (trace->str + trace->len, str, n + 1);
  trace->len += n;
}

static void trace_take (struct trace *trace)
{
  void *samples[16] = { NULL };
  dds_sample_info_t info[16];
  dds_return_t n;
  while ((n = dds_take (trace->rd, samples, info, 16, 16)) > 0)
  {
    for (dds_return_t i = 0; i < n; i++)
    {
      uint32_t key;
      int32_t value;
      char buf[64];
      trace->type->get (samples[i], &key, &value);
      if (info[i].valid_data)
        (void) snprintf (buf, sizeof (buf), "%s%u=%d", trace->len ? " " : "", key, value);
      else
        (void) snprintf (buf, sizeof (buf), "%s%u", trace->len ? " " : "", key);
      trace_append (trace, buf);
      switch (info[i].instance_state)
      {
        case DDS_IST_ALIVE: break;
        case DDS_IST_NOT_ALIVE_DISPOSED: trace_append (trace, "!"); break;
        case DDS_IST_NOT_ALIVE_NO_WRITERS: trace_append (trace, "?"); break;
      }
    }
    const dds_return_t rc = dds_return_loan (trace->rd, samples, n);
    CU_ASSERT_EQ_FATAL (rc, 0);
  }
  CU_ASSERT_EQ_FATAL (n, 0);
}

static bool trace_complete (void *varg)
{
  struct trace *trace = varg;
  trace_take (trace);
  return trace->len >= strlen (trace->expected);
}

/* Stable sort of the space-separated samples by key */
static void sort_by_key (char *dst, size_t size, const char *src)
{
  const char *samples[256];
  size_t n = 0, len = 0;
  for (const char *s = src; *s != 0; s += strcspn (s, " "), s += (*s == ' '))
  {
    CU_ASSERT_FATAL (n < sizeof (samples) / sizeof (samples[0]));
    size_t i = n++;
    for (; i > 0 && strtoul (samples[i - 1], NULL, 10) > strtoul (s, NULL, 10); i--)
      samples[i] = samples[i - 1];
    samples[i] = s;
  }
  dst[0] = 0;
  for (size_t i = 0; i < n; i++)
    len += (size_t) snprintf (dst + len, size - len, "%s%.*s", i ? " " : "", (int) strcspn (samples[i], " "), samples[i]);
}

void test_expect (dds_entity_t rd, const struct test_type *type, const char *expected)
{
  struct trace trace = { .rd = rd, .type = type, .expected = expected, .len = 0, .str = "" };
  (void) test_wait_until (trace_complete, &trace, TEST_TIMEOUT);
  dds_sleepfor (TEST_SETTLE_TIME);
  trace_take (&trace);
  char actual_sorted[sizeof (trace.str)], expected_sorted[sizeof (trace.str)];
  sort_by_key (actual_sorted, sizeof (actual_sorted), trace.str);
  sort_by_key (expected_sorted, sizeof (expected_sorted), expected);
  CU_ASSERT_STREQ_FATAL (actual_sorted, expected_sorted);
}
