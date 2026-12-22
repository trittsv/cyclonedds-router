// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <string.h>

#include "dds/ddsi/ddsi_keyhash.h"
#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/md5.h"

#include "TestTypes.h"
#include "dds__router_sertype.h"
#include "test_common.h"

enum identity_source {
  FROM_NOTHING,
  FROM_KEYHASH,
  FROM_TYPE
};

static struct ddsi_sertype *create_sertype (const dds_topic_descriptor_t *desc, enum identity_source idsrc)
{
  struct ddsi_sertype *st = dds__router_sertype_new (desc->m_typename, desc->m_nkeys > 0, (idsrc == FROM_TYPE) ? desc : NULL);
  CU_ASSERT_NEQ_FATAL (st, NULL);
  /* If not requested Cyclone doesn't send it, like some other implementations */
  if (idsrc != FROM_KEYHASH)
    st->request_keyhash = 0;
  return st;
}

/* The sertype returned is the one actually in use, which is valid as long as the endpoint exists */
static dds_entity_t create_opaque (dds_entity_t (*create) (dds_entity_t, dds_entity_t, const dds_qos_t *, const dds_listener_t *),
  dds_entity_t pp, const char *topic_name, const dds_topic_descriptor_t *desc, enum identity_source idsrc, struct ddsi_sertype **st)
{
  *st = create_sertype (desc, idsrc);
  const dds_entity_t tp = dds_create_topic_sertype (pp, topic_name, st, NULL, NULL, NULL);
  CU_ASSERT_GT_FATAL (tp, 0);
  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t ep = create (pp, tp, qos, NULL);
  CU_ASSERT_GT_FATAL (ep, 0);
  dds_delete_qos (qos);
  return ep;
}

struct take_arg {
  dds_entity_t rd;
  struct ddsi_serdata *sd;
};

static bool try_takecdr (void *varg)
{
  struct take_arg *arg = varg;
  dds_sample_info_t si;
  const dds_return_t n = dds_takecdr (arg->rd, &arg->sd, 1, &si, DDS_ANY_STATE);
  CU_ASSERT_GEQ_FATAL (n, 0);
  return n == 1;
}

static struct ddsi_serdata *takecdr (dds_entity_t rd)
{
  struct take_arg arg = { .rd = rd, .sd = NULL };
  const bool taken = test_wait_until (try_takecdr, &arg, TEST_TIMEOUT);
  CU_ASSERT_FATAL (taken);
  return arg.sd;
}

static struct ddsi_serdata *from_bytes (const struct ddsi_sertype *st, enum ddsi_serdata_kind kind, const void *data, size_t size)
{
  const ddsrt_iovec_t iov = { .iov_base = (void *) data, .iov_len = (ddsrt_iov_len_t) size };
  return ddsi_serdata_from_ser_iov (st, kind, 1, &iov, size);
}

static bool same_keyhash (const struct ddsi_serdata *a, const struct ddsi_serdata *b)
{
  ddsi_keyhash_t x, y;
  ddsi_serdata_get_keyhash (a, &x, false);
  ddsi_serdata_get_keyhash (b, &y, false);
  return memcmp (&x, &y, sizeof (x)) == 0;
}

static bool same_bytes (const struct ddsi_serdata *a, const struct ddsi_serdata *b)
{
  const uint32_t size = ddsi_serdata_size (a);
  if (size != ddsi_serdata_size (b))
    return false;
  char *x = ddsrt_malloc (size), *y = ddsrt_malloc (size);
  ddsi_serdata_to_ser (a, 0, size, x);
  ddsi_serdata_to_ser (b, 0, size, y);
  const bool equal = memcmp (x, y, size) == 0;
  ddsrt_free (x);
  ddsrt_free (y);
  return equal;
}

/* Compares the key hash with the one that Cyclone calculates for the type */
static bool correct_keyhash (dds_entity_t typed_endpoint, const struct ddsi_serdata *sd)
{
  const struct ddsi_sertype *st;
  const dds_return_t rc = dds_get_entity_sertype (typed_endpoint, &st);
  CU_ASSERT_EQ_FATAL (rc, 0);
  ddsrt_iovec_t iov;
  struct ddsi_serdata *ref = ddsi_serdata_to_ser_ref (sd, 0, ddsi_serdata_size (sd), &iov);
  struct ddsi_serdata *typed = ddsi_serdata_from_ser_iov (st, sd->kind, 1, &iov, ddsi_serdata_size (sd));
  CU_ASSERT_NEQ_FATAL (typed, NULL);
  ddsi_serdata_to_ser_unref (ref, &iov);
  const bool equal = same_keyhash (sd, typed);
  ddsi_serdata_unref (typed);
  return equal;
}

/* Data gets from an application in one domain to one in another, unchanged and with the source
   timestamp, whether or not there is any information on the type */
static void forward_data (enum identity_source idsrc)
{
  const dds_entity_t app1 = test_create_participant (1), router1 = test_create_participant (1);
  const dds_entity_t app2 = test_create_participant (2), router2 = test_create_participant (2);
  const dds_entity_t check1 = test_create_participant (1), check2 = test_create_participant (2);
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    struct ddsi_sertype *st_rd, *st_wr, *st_check;
    const dds_entity_t app_wr = test_create_writer (app1, type, type->name, NULL);
    const dds_entity_t rd = create_opaque (dds_create_reader, router1, type->name, type->desc, idsrc, &st_rd);
    const dds_entity_t wr = create_opaque (dds_create_writer, router2, type->name, type->desc, idsrc, &st_wr);
    const dds_entity_t app_rd = test_create_reader (app2, type, type->name, NULL);
    /* if one reader requests the key hash all get it, so these have to use the same source */
    const dds_entity_t check_in = create_opaque (dds_create_reader, check1, type->name, type->desc, idsrc, &st_check);
    const dds_entity_t check_out = create_opaque (dds_create_reader, check2, type->name, type->desc, idsrc, &st_check);
    test_wait_matched (app_wr, 2);
    test_wait_matched (rd, 1);
    test_wait_matched (check_in, 1);
    test_wait_matched (wr, 2);
    test_wait_matched (app_rd, 1);
    test_wait_matched (check_out, 1);

    struct ddsi_serdata *sds[3];
    for (uint32_t j = 0; j < 3; j++)
    {
      const uint32_t key = (j == 2) ? 2 : 1;
      dds_return_t rc = type->apply (dds_write, app_wr, key, (int32_t) j);
      CU_ASSERT_EQ_FATAL (rc, 0);
      sds[j] = takecdr (rd);
      struct ddsi_serdata *in = takecdr (check_in);

      enum dds__router_identity identity = DDS__ROUTER_IDENTITY_KEYLESS;
      if (type->has_key)
        identity = (idsrc == FROM_NOTHING) ? DDS__ROUTER_IDENTITY_NONE : DDS__ROUTER_IDENTITY_KEYHASH;
      CU_ASSERT_EQ_FATAL (dds__router_serdata_identity (sds[j]), identity);
      CU_ASSERT_FATAL (same_bytes (sds[j], in));
      if (type->has_key)
        CU_ASSERT_EQ_FATAL (correct_keyhash (app_wr, sds[j]), idsrc != FROM_NOTHING);

      struct ddsi_serdata *sd = dds__router_serdata_convert (st_wr, sds[j]);
      CU_ASSERT_NEQ_FATAL (sd, NULL);
      rc = dds_forwardcdr (wr, sd);
      CU_ASSERT_EQ_FATAL (rc, 0);
      struct ddsi_serdata *out = takecdr (check_out);
      CU_ASSERT_FATAL (same_bytes (in, out));
      CU_ASSERT_EQ_FATAL (in->timestamp.v, out->timestamp.v);
      if (type->has_key)
        CU_ASSERT_EQ_FATAL (correct_keyhash (app_rd, out), idsrc != FROM_NOTHING);
      ddsi_serdata_unref (in);
      ddsi_serdata_unref (out);
      const char *expected[2][3] = { { "0=0", "0=1", "0=2" }, { "1=0", "1=1", "2=2" } };
      test_expect (app_rd, type, expected[type->has_key][j]);
    }
    /* same instance for the first two, but only if there's a basis for saying so */
    CU_ASSERT_EQ_FATAL (ddsi_serdata_eqkey (sds[0], sds[1]), !(type->has_key && idsrc == FROM_NOTHING));
    CU_ASSERT_EQ_FATAL (ddsi_serdata_eqkey (sds[0], sds[2]), !type->has_key);
    for (uint32_t j = 0; j < 3; j++)
      ddsi_serdata_unref (sds[j]);
  }
}

CU_Test (router_sertype, forward_data_from_nothing, .fini = test_fini, .timeout = 30)
{
  forward_data (FROM_NOTHING);
}

CU_Test (router_sertype, forward_data_from_keyhash, .fini = test_fini, .timeout = 30)
{
  forward_data (FROM_KEYHASH);
}

CU_Test (router_sertype, forward_data_from_type, .fini = test_fini, .timeout = 30)
{
  forward_data (FROM_TYPE);
}

/* Data that needs to be reassembled from many messages */
CU_Test (router_sertype, forward_fragmented, .fini = test_fini, .timeout = 30)
{
  const dds_topic_descriptor_t *desc = &RouterTest_Blob_desc;
  const dds_entity_t app1 = test_create_participant (1), router1 = test_create_participant (1);
  const dds_entity_t app2 = test_create_participant (2), router2 = test_create_participant (2);
  struct ddsi_sertype *st_rd, *st_wr;
  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t app_wr = dds_create_writer (app1, dds_create_topic (app1, desc, "blob", NULL, NULL), qos, NULL);
  const dds_entity_t app_rd = dds_create_reader (app2, dds_create_topic (app2, desc, "blob", NULL, NULL), qos, NULL);
  dds_delete_qos (qos);
  const dds_entity_t rd = create_opaque (dds_create_reader, router1, "blob", desc, FROM_KEYHASH, &st_rd);
  const dds_entity_t wr = create_opaque (dds_create_writer, router2, "blob", desc, FROM_KEYHASH, &st_wr);
  test_wait_matched (app_wr, 1);
  test_wait_matched (rd, 1);
  test_wait_matched (wr, 1);
  test_wait_matched (app_rd, 1);

  /* sizes with a different alignment at the end */
  for (uint32_t size = 200000; size < 200004; size++)
  {
    RouterTest_Blob blob = { .id = size, .data = { ._length = size, ._maximum = size, ._buffer = ddsrt_malloc (size) } };
    for (uint32_t i = 0; i < size; i++)
      blob.data._buffer[i] = (uint8_t) (i * 7 + (i >> 8));
    dds_return_t rc = dds_write (app_wr, &blob);
    CU_ASSERT_EQ_FATAL (rc, 0);
    struct ddsi_serdata *sd = takecdr (rd);
    CU_ASSERT_EQ_FATAL (dds__router_serdata_identity (sd), DDS__ROUTER_IDENTITY_KEYHASH);
    rc = dds_forwardcdr (wr, dds__router_serdata_convert (st_wr, sd));
    CU_ASSERT_EQ_FATAL (rc, 0);
    ddsi_serdata_unref (sd);

    struct ddsi_serdata *result = takecdr (app_rd);
    RouterTest_Blob received;
    memset (&received, 0, sizeof (received));
    const bool ok = ddsi_serdata_to_sample (result, &received, NULL, NULL);
    CU_ASSERT_FATAL (ok);
    CU_ASSERT_EQ_FATAL (received.id, size);
    CU_ASSERT_EQ_FATAL (received.data._length, size);
    CU_ASSERT_EQ_FATAL (memcmp (received.data._buffer, blob.data._buffer, size), 0);
    dds_sample_free (&received, desc, DDS_FREE_CONTENTS);
    ddsi_serdata_unref (result);
    ddsrt_free (blob.data._buffer);
  }
}

#define CDR_BE 0, 0, 0, 0
#define CDR_LE 0, 1, 0, 0
#define CDR2_LE 0, 7, 0, 0
#define KEY_3_LE 3, 0, 0, 0
#define KEY_3_BE 0, 0, 0, 3

/* Dispose and unregister can be written with only the serialized key, for all sources of the identity */
CU_Test (router_sertype, write_lifecycle, .fini = test_fini, .timeout = 30)
{
  static const unsigned char key[] = { CDR_LE, KEY_3_LE };
  static const unsigned char data[] = { CDR_LE, KEY_3_LE, 10, 0, 0, 0 };
  const struct test_type *type = &test_types[0];
  const dds_entity_t app = test_create_participant (1);
  const dds_entity_t router = test_create_participant (1);
  for (int k = 0; k < 2; k++)
  {
    const enum identity_source idsrc = k ? FROM_TYPE : FROM_NOTHING;
    const char *topic_name = k ? "type" : "nothing";
    struct ddsi_sertype *st;
    const dds_entity_t wr = create_opaque (dds_create_writer, router, topic_name, type->desc, idsrc, &st);
    const dds_entity_t rd = test_create_reader (app, type, topic_name, NULL);
    test_wait_matched (wr, 1);
    test_wait_matched (rd, 1);
    static const struct {
      bool has_data;
      uint32_t statusinfo;
      const char *expected;
    } steps[] = {
      { true, 0, "3=10" },
      { false, DDSI_STATUSINFO_DISPOSE, "3!" },
      { true, 0, "3=10" },
      { false, DDSI_STATUSINFO_UNREGISTER, "3?" },
      { true, DDSI_STATUSINFO_DISPOSE, "3=10!" }
    };
    for (size_t i = 0; i < sizeof (steps) / sizeof (steps[0]); i++)
    {
      struct ddsi_serdata *sd = steps[i].has_data ? from_bytes (st, SDK_DATA, data, sizeof (data)) : from_bytes (st, SDK_KEY, key, sizeof (key));
      CU_ASSERT_NEQ_FATAL (sd, NULL);
      sd->statusinfo = steps[i].statusinfo;
      sd->timestamp.v = dds_time ();
      const dds_return_t rc = dds_forwardcdr (wr, sd);
      CU_ASSERT_EQ_FATAL (rc, 0);
      test_expect (rd, type, steps[i].expected);
    }
  }
}

static void check_keyhash (const struct ddsi_serdata *sd, const unsigned char expected[16])
{
  ddsi_keyhash_t kh;
  CU_ASSERT_NEQ_FATAL (sd, NULL);
  CU_ASSERT_EQ_FATAL (dds__router_serdata_identity (sd), DDS__ROUTER_IDENTITY_KEYHASH);
  ddsi_serdata_get_keyhash (sd, &kh, false);
  CU_ASSERT_EQ_FATAL (memcmp (kh.value, expected, sizeof (kh.value)), 0);
}

/* Key hash calculation doesn't depend on whether it is a full sample, nor on the encoding */
CU_Test (router_sertype, calc_keyhash)
{
  static const struct {
    enum ddsi_serdata_kind kind;
    size_t size;
    unsigned char bytes[12];
  } keyed[] = {
    { SDK_DATA, 12, { CDR_LE, KEY_3_LE, 10, 0, 0, 0 } },
    { SDK_DATA, 12, { CDR_BE, KEY_3_BE, 0, 0, 0, 10 } },
    { SDK_DATA, 12, { CDR2_LE, KEY_3_LE, 10, 0, 0, 0 } },
    { SDK_KEY, 8, { CDR_LE, KEY_3_LE } },
    { SDK_KEY, 8, { CDR_BE, KEY_3_BE } },
    { SDK_KEY, 8, { CDR2_LE, KEY_3_LE } }
  };
  static const unsigned char expected[16] = { KEY_3_BE };
  struct ddsi_sertype *st = create_sertype (&RouterTest_Keyed_desc, FROM_TYPE);
  for (size_t i = 0; i < sizeof (keyed) / sizeof (keyed[0]); i++)
  {
    struct ddsi_serdata *sd = from_bytes (st, keyed[i].kind, keyed[i].bytes, keyed[i].size);
    check_keyhash (sd, expected);
    ddsi_serdata_unref (sd);
  }
  ddsi_sertype_unref (st);

  /* The number of padding bytes, here 2, is in the header */
  static const unsigned char long_key[] = { 0, 1, 0, 2, 2, 0, 0, 0, 'a', 0, 0, 0 };
  static const unsigned char long_data[] = { CDR_LE, 2, 0, 0, 0, 'a', 0, 0, 0, 10, 0, 0, 0 };
  static const unsigned char hashed[] = { 0, 0, 0, 2, 'a', 0 };
  unsigned char md5[16];
  ddsrt_md5_state_t md5st;
  ddsrt_md5_init (&md5st);
  ddsrt_md5_append (&md5st, hashed, sizeof (hashed));
  ddsrt_md5_finish (&md5st, md5);
  st = create_sertype (&RouterTest_LongKey_desc, FROM_TYPE);
  struct ddsi_serdata *sd = from_bytes (st, SDK_KEY, long_key, sizeof (long_key));
  check_keyhash (sd, md5);
  ddsi_serdata_unref (sd);
  sd = from_bytes (st, SDK_DATA, long_data, sizeof (long_data));
  check_keyhash (sd, md5);
  ddsi_serdata_unref (sd);
  ddsi_sertype_unref (st);
}

/* A dispose may consist of only a key hash. Whether that can be forwarded depends on the type. */
CU_Test (router_sertype, from_keyhash)
{
  static const unsigned char key[] = { CDR_BE, KEY_3_BE };
  static const struct {
    const dds_topic_descriptor_t *desc;
    enum identity_source idsrc;
    enum dds__router_identity identity;
    uint32_t size;
  } tests[] = {
    { &RouterTest_Keyed_desc, FROM_TYPE, DDS__ROUTER_IDENTITY_KEYHASH, 8 },
    { &RouterTest_Keyed_desc, FROM_KEYHASH, DDS__ROUTER_IDENTITY_KEYHASH, 0 },
    { &RouterTest_LongKey_desc, FROM_TYPE, DDS__ROUTER_IDENTITY_KEYHASH, 0 },
    { &RouterTest_Keyless_desc, FROM_KEYHASH, DDS__ROUTER_IDENTITY_KEYLESS, 4 }
  };
  const ddsi_keyhash_t kh = { .value = { KEY_3_BE } };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    struct ddsi_sertype *st = create_sertype (tests[i].desc, tests[i].idsrc);
    struct ddsi_serdata *sd = ddsi_serdata_from_keyhash (st, &kh);
    CU_ASSERT_NEQ_FATAL (sd, NULL);
    CU_ASSERT_EQ_FATAL (sd->kind, SDK_KEY);
    CU_ASSERT_EQ_FATAL (dds__router_serdata_identity (sd), tests[i].identity);
    CU_ASSERT_EQ_FATAL (ddsi_serdata_size (sd), tests[i].size);
    CU_ASSERT_EQ_FATAL (dds__router_serdata_has_payload (sd), tests[i].size > 0);
    if (tests[i].size == sizeof (key))
    {
      unsigned char buf[sizeof (key)];
      ddsi_serdata_to_ser (sd, 0, sizeof (buf), buf);
      CU_ASSERT_EQ_FATAL (memcmp (buf, key, sizeof (key)), 0);
    }
    struct ddsi_serdata *converted = dds__router_serdata_convert (st, sd);
    CU_ASSERT_EQ_FATAL (converted != NULL, tests[i].size > 0);
    if (converted)
      ddsi_serdata_unref (converted);
    ddsi_serdata_unref (sd);
    ddsi_sertype_unref (st);
  }
}

/* Without the type anything goes as long as there's a header, with it the data must be valid */
CU_Test (router_sertype, malformed)
{
  static const struct {
    enum ddsi_serdata_kind kind;
    size_t size;
    unsigned char bytes[12];
    bool opaque_ok;
  } tests[] = {
    { SDK_DATA, 3, { 0, 1, 0 }, false },
    { SDK_DATA, 4, { CDR_LE }, true },
    { SDK_DATA, 10, { CDR_LE, KEY_3_LE, 10, 0 }, true },
    { SDK_KEY, 6, { CDR_LE, 3, 0 }, true },
    { SDK_DATA, 12, { 0x7f, 0xff, 0, 0, KEY_3_LE, 10, 0, 0, 0 }, true },
    { SDK_DATA, 5, { 0, 1, 0, 3, 0 }, true }
  };
  struct ddsi_sertype *opaque = create_sertype (&RouterTest_Keyed_desc, FROM_NOTHING);
  struct ddsi_sertype *typed = create_sertype (&RouterTest_Keyed_desc, FROM_TYPE);
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    struct ddsi_serdata *sd = from_bytes (opaque, tests[i].kind, tests[i].bytes, tests[i].size);
    CU_ASSERT_EQ_FATAL (sd != NULL, tests[i].opaque_ok);
    if (sd)
      ddsi_serdata_unref (sd);
    sd = from_bytes (typed, tests[i].kind, tests[i].bytes, tests[i].size);
    CU_ASSERT_EQ_FATAL (sd, NULL);
  }
  ddsi_sertype_unref (opaque);
  ddsi_sertype_unref (typed);
}

CU_Test (router_sertype, create_and_compare)
{
  CU_ASSERT_EQ (dds__router_sertype_new ("T", false, &RouterTest_Keyed_desc), NULL);
  CU_ASSERT_EQ (dds__router_sertype_new ("T", true, &RouterTest_Keyless_desc), NULL);

  /* types with the same name can be different */
  struct ddsi_sertype *st[] = {
    dds__router_sertype_new ("T", false, NULL),
    dds__router_sertype_new ("T", true, NULL),
    dds__router_sertype_new ("T", true, &RouterTest_Keyed_desc),
    dds__router_sertype_new ("T", true, &RouterTest_LongKey_desc),
    dds__router_sertype_new ("U", true, &RouterTest_LongKey_desc)
  };
  struct ddsi_sertype *same = dds__router_sertype_new ("T", true, &RouterTest_Keyed_desc);
  const size_t n = sizeof (st) / sizeof (st[0]);
  for (size_t i = 0; i < n; i++)
  {
    CU_ASSERT_FATAL (dds__router_sertype_is_opaque (st[i]));
    for (size_t j = 0; j < n; j++)
      CU_ASSERT_EQ (ddsi_sertype_equal (st[i], st[j]), i == j);
    CU_ASSERT_EQ (ddsi_sertype_equal (st[i], same), i == 2);
  }
  CU_ASSERT_EQ (ddsi_sertype_hash (st[2]), ddsi_sertype_hash (same));
  for (size_t i = 0; i < n; i++)
    ddsi_sertype_unref (st[i]);
  ddsi_sertype_unref (same);
}
