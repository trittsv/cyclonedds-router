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
#if defined (__APPLE__)
#include <dlfcn.h>
#endif

#include "dds/ddsrt/environ.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/router/router.h"

#include "Fleet.h"
#include "TestTypes.h"
#include "test_common.h"

/* These use the router the way an application does: plugins use the functions exported by the shared
   library, so the router has to be the one in that library as well. */

#define STD "<Plugin type=\"std_transforms\"/>"
#define TEST "<Plugin type=\"test_plugin\"/>"
#define TYPES(xml) "</Plugins><Types>" xml "</Types><Plugins>"
#define IDL(name) "<Idl file=\"" TEST_IDL_DIR "/" name "\"/>"

static char *create_config (const char *plugins, const char *routes)
{
  char *config1 = test_domain_config (1), *config2 = test_domain_config (2), *config;
  (void) ddsrt_asprintf (&config,
    "<CycloneDDSRouter><Plugins>%s</Plugins>"
    "<Domains><Domain name=\"src\" id=\"101\">%s</Domain><Domain name=\"dst\" id=\"102\">%s</Domain></Domains>"
    "<Routes>%s</Routes></CycloneDDSRouter>", plugins, config1, config2, routes);
  ddsrt_free (config1);
  ddsrt_free (config2);
  return config;
}

static dds_router_t *start_router_config (char *config)
{
  dds_router_t *router;
  dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  ddsrt_free (config);
  rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return router;
}

/* A single route from wire domain 1 to 2 */
static dds_router_t *start_router (const char *plugins, const char *components)
{
  char *route;
  (void) ddsrt_asprintf (&route, "<Route name=\"r\" from=\"src\" to=\"dst\">%s</Route>", components);
  dds_router_t *router = start_router_config (create_config (plugins, route));
  ddsrt_free (route);
  return router;
}

/* Processors instead of routes */
static char *create_processors_config (const char *plugins, const char *processors)
{
  char *config1 = test_domain_config (1), *config2 = test_domain_config (2), *config;
  (void) ddsrt_asprintf (&config,
    "<CycloneDDSRouter><Plugins>%s</Plugins>"
    "<Domains><Domain name=\"src\" id=\"101\">%s</Domain><Domain name=\"dst\" id=\"102\">%s</Domain></Domains>"
    "<Processors>%s</Processors></CycloneDDSRouter>", plugins, config1, config2, processors);
  ddsrt_free (config1);
  ddsrt_free (config2);
  return config;
}

static dds_router_t *start_processors (const char *plugins, const char *processors)
{
  return start_router_config (create_processors_config (plugins, processors));
}

static void write (const struct test_type *type, dds_entity_t wr, uint32_t key, int32_t value)
{
  const dds_return_t rc = type->apply (dds_write, wr, key, value);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

CU_Test (router_plugin, topic_rename, .fini = test_fini, .timeout = 60)
{
  static const char *names[][2] = { { "rt/a", "src/a_101" }, { "rt/b/c", "src/b/c_101" }, { "other", "x/other" } };
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (STD,
    "<TopicRename match=\"rt/*\" replace=\"${source.name}/\\1\" postfix=\"_${source.id}\"/><TopicRename match=\"o*\" prefix=\"x/\"/>");
  for (int32_t i = 0; i < 3; i++)
  {
    const dds_entity_t wr = test_create_writer (app1, type, names[i][0], NULL);
    const dds_entity_t rd = test_create_reader (app2, type, names[i][1], NULL);
    test_wait_matched (rd, 1);
    write (type, wr, 1, 10);
    test_expect (rd, type, "1=10");
  }
  dds_router_delete (router);
}

/* The partitions of the writer that a reader for all partitions matches, separated by a comma */
static void expect_partitions (dds_entity_t rd, const char *expected)
{
  dds_instance_handle_t ih;
  test_wait_matched (rd, 1);
  const dds_return_t n_matched = dds_get_matched_publications (rd, &ih, 1);
  CU_ASSERT_EQ_FATAL (n_matched, 1);
  dds_builtintopic_endpoint_t *ep = dds_get_matched_publication_data (rd, ih);
  CU_ASSERT_NEQ_FATAL (ep, NULL);
  uint32_t n = 0;
  char **partitions = NULL, actual[256] = "";
  (void) dds_qget_partition (ep->qos, &n, &partitions);
  size_t len = 0;
  for (uint32_t i = 0; i < n; i++)
  {
    len += (size_t) snprintf (actual + len, sizeof (actual) - len, "%s%s", i ? "," : "", partitions[i]);
    dds_free (partitions[i]);
  }
  dds_free (partitions);
  dds_builtintopic_free_endpoint (ep);
  CU_ASSERT_STREQ_FATAL (actual, expected);
}

CU_Test (router_plugin, partition, .fini = test_fini, .timeout = 60)
{
  static const struct { const char *partitions[3]; uint32_t n; const char *expected; } tests[] = {
    { { NULL }, 0, "src/default_x" },
    { { "" }, 1, "src/default_x" },
    { { "robot7" }, 1, "src/fleet/7_x" },
    { { "a", "b", "c" }, 3, "src/b_x,src/a_x,src/c_x" }
  };
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (STD,
    "<Partition><Map from=\"\" to=\"default\"/><Map from=\"robot*\" to=\"fleet/\\1\"/><Map from=\"a\" to=\"b\"/><Map from=\"b\" to=\"a\"/>"
    "<Prefix>${source.name}/</Prefix><Postfix>_x</Postfix></Partition>");
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char name[16];
    (void) snprintf (name, sizeof (name), "topic_%d", (int) i);
    const dds_entity_t rd = test_create_reader (app2, type, name, "*");
    dds_qos_t *qos = test_create_qos ();
    if (tests[i].n > 0)
      dds_qset_partition (qos, tests[i].n, (const char **) tests[i].partitions);
    const dds_entity_t wr = dds_create_writer (app1, dds_create_topic (app1, type->desc, name, NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (wr, 0);
    dds_delete_qos (qos);
    expect_partitions (rd, tests[i].expected);
    write (type, wr, 1, 10);
    test_expect (rd, type, "1=10");
  }
  dds_router_delete (router);
}

/* Forwarding some of the partitions, for splitting a topic by partition */
CU_Test (router_plugin, partition_unmatched, .fini = test_fini, .timeout = 60)
{
  static const struct { const char *partitions[2]; const char *expected; } tests[] = {
    { { "a", "robot1" }, "x1" }, { { "dst", "src" }, "y" }, { { "a", "b" }, NULL }
  };
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (STD, "<Partition unmatched=\"drop\"><Map from=\"robot*\" to=\"x\\1\"/><Map from=\"${target.name}\" to=\"y\"/></Partition>");
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char name[16];
    (void) snprintf (name, sizeof (name), "topic_%d", (int) i);
    const dds_entity_t rd = test_create_reader (app2, type, name, "*");
    dds_qos_t *qos = test_create_qos ();
    dds_qset_partition (qos, 2, (const char **) tests[i].partitions);
    const dds_entity_t wr = dds_create_writer (app1, dds_create_topic (app1, type->desc, name, NULL, NULL), qos, NULL);
    CU_ASSERT_GT_FATAL (wr, 0);
    dds_delete_qos (qos);
    test_wait_matched (wr, 1);
    if (tests[i].expected)
      expect_partitions (rd, tests[i].expected);
    write (type, wr, 1, 10);
    test_expect (rd, type, tests[i].expected ? "1=10" : "");
  }
  dds_router_delete (router);
}

CU_Test (router_plugin, qos, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2), late_app2 = test_create_participant (2);
  dds_router_t *router = start_router (STD,
    "<Qos>"
      "<Reliability kind=\"reliable\" max_blocking_time=\"2s\"/><Durability kind=\"transient_local\"/><History kind=\"keep_last\" depth=\"2\"/>"
      "<Deadline period=\"10min\"/><LatencyBudget duration=\"1.5ms\"/><Lifespan duration=\"inf\"/>"
      "<Ownership kind=\"exclusive\" strength=\"-3\"/><TransportPriority value=\"4\"/>"
    "</Qos>");
  /* the source is best-effort and volatile */
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, DDS_RELIABILITY_BEST_EFFORT, 0);
  dds_qset_userdata (qos, "abc", 3);
  const dds_entity_t wr = dds_create_writer (app1, dds_create_topic (app1, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  dds_delete_qos (qos);

  qos = test_create_qos ();
  dds_qset_ownership (qos, DDS_OWNERSHIP_EXCLUSIVE);
  dds_qset_latency_budget (qos, DDS_MSECS (2)); /* no match if it is less than that of the writer */
  const dds_entity_t rd = dds_create_reader (app2, dds_create_topic (app2, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  test_wait_matched (rd, 1);
  test_wait_matched (wr, 1);
  dds_instance_handle_t ih;
  const dds_return_t n = dds_get_matched_publications (rd, &ih, 1);
  CU_ASSERT_EQ_FATAL (n, 1);
  dds_builtintopic_endpoint_t *ep = dds_get_matched_publication_data (rd, ih);
  CU_ASSERT_NEQ_FATAL (ep, NULL);
  dds_duration_t d;
  int32_t x;
  void *userdata;
  size_t size;
  CU_ASSERT_FATAL (dds_qget_deadline (ep->qos, &d) && d == DDS_SECS (600));
  CU_ASSERT_FATAL (dds_qget_latency_budget (ep->qos, &d) && d == DDS_USECS (1500));
  CU_ASSERT_FATAL (dds_qget_ownership_strength (ep->qos, &x) && x == -3);
  CU_ASSERT_FATAL (dds_qget_transport_priority (ep->qos, &x) && x == 4);
  /* everything else remains the same */
  CU_ASSERT_FATAL (dds_qget_userdata (ep->qos, &userdata, &size) && size == 3 && memcmp (userdata, "abc", 3) == 0);
  dds_free (userdata);
  dds_builtintopic_free_endpoint (ep);

  for (int32_t i = 1; i <= 3; i++)
  {
    char expected[16];
    (void) snprintf (expected, sizeof (expected), "1=%d", (int) i);
    write (type, wr, 1, i);
    test_expect (rd, type, expected);
  }
  const dds_entity_t late = dds_create_reader (late_app2, dds_create_topic (late_app2, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (late, 0);
  dds_delete_qos (qos);
  test_expect (late, type, "1=2 1=3");
  dds_router_delete (router);
}

/* Changing data, and dropping individual writers and samples */
CU_Test (router_plugin, samples, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (TEST "<Plugin type=\"size_limit\"/>", "<SetValue value=\"42\" drop_topic=\"dropped\"/><SizeLimit bytes=\"1000\"/>");
  const dds_entity_t wr = test_create_writer (app1, type, "topic", NULL), wr_dropped = test_create_writer (app1, type, "dropped", NULL);
  const dds_entity_t rd = test_create_reader (app2, type, "topic", NULL), rd_dropped = test_create_reader (app2, type, "dropped", NULL);
  test_wait_matched (rd, 1);
  write (type, wr, 1, 10);
  test_expect (rd, type, "1=42");
  dds_return_t rc = type->apply (dds_dispose, wr, 1, 0);
  CU_ASSERT_EQ_FATAL (rc, 0);
  test_expect (rd, type, "1!");
  test_wait_matched (wr_dropped, 1);
  write (type, wr_dropped, 1, 10);
  test_expect (rd_dropped, type, "");
  test_wait_matched (rd_dropped, 0);

  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t wr_blob = dds_create_writer (app1, dds_create_topic (app1, &RouterTest_Blob_desc, "blob", NULL, NULL), qos, NULL);
  const dds_entity_t rd_blob = dds_create_reader (app2, dds_create_topic (app2, &RouterTest_Blob_desc, "blob", NULL, NULL), qos, NULL);
  CU_ASSERT_FATAL (wr_blob > 0 && rd_blob > 0);
  dds_delete_qos (qos);
  test_wait_matched (rd_blob, 1);
  for (uint32_t i = 0; i < 2; i++)
  {
    const uint32_t blob_size = i ? 100 : 2000;
    RouterTest_Blob blob = { .id = i, .data = { ._length = blob_size, ._maximum = blob_size, ._buffer = ddsrt_calloc (1, blob_size) } };
    rc = dds_write (wr_blob, &blob);
    CU_ASSERT_EQ_FATAL (rc, 0);
    ddsrt_free (blob.data._buffer);
  }
  dds_sleepfor (TEST_SETTLE_TIME);
  void *samples[2] = { NULL };
  dds_sample_info_t si[2];
  const dds_return_t n = dds_take (rd_blob, samples, si, 2, 2);
  CU_ASSERT_EQ_FATAL (n, 1);
  CU_ASSERT_EQ_FATAL (((const RouterTest_Blob *) samples[0])->id, 1);
  (void) dds_return_loan (rd_blob, samples, n);
  dds_router_delete (router);
}

/* Accessing the data with a type that is part of the plugin */
CU_Test (router_plugin, typed, .fini = test_fini, .timeout = 60)
{
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (TEST, "<AddOne/><AddOne/>");
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    const bool supported = (strcmp (type->name, "RouterTest::Keyed") == 0 || strcmp (type->name, "RouterTestNoTypeInfo::LongKey") == 0);
    const dds_entity_t wr = test_create_writer (app1, type, type->name, NULL);
    const dds_entity_t rd = test_create_reader (app2, type, type->name, NULL);
    test_wait_matched (rd, 1);
    write (type, wr, 1, 10);
    test_expect (rd, type, supported ? "1=12" : "");
    if (i > 0)
      continue;
    const dds_return_t rc = type->apply (dds_dispose, wr, 1, 0);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, "1!");
  }
  dds_router_delete (router);
}

/* If the type is needed nothing is forwarded without knowing it */
enum type_source { TYPE_NONE, TYPE_PLUGIN, TYPE_IDL };

static void test_needs_type (const char *plugins, enum type_source source)
{
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (plugins, "<DropOdd/>");
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    /* the plugin only has the types with a key */
    const bool known = type->has_type_info || source == TYPE_IDL || (source == TYPE_PLUGIN && type->has_key);
    const dds_entity_t wr = test_create_writer (app1, type, type->name, NULL);
    const dds_entity_t rd = test_create_reader (app2, type, type->name, NULL);
    if (known)
    {
      test_wait_matched (wr, 1);
      test_wait_matched (rd, 1);
    }
    /* one at a time, because at first the reader may be a late joiner that only gets the last one */
    for (int32_t value = 10; value <= 12; value++)
    {
      char expected[16];
      (void) snprintf (expected, sizeof (expected), "%d=%d", type->has_key ? 1 : 0, (int) value);
      write (type, wr, 1, value);
      test_expect (rd, type, (known && value != 11) ? expected : "");
    }
    if (!known)
    {
      test_wait_matched (rd, 0);
      test_wait_matched (wr, 0);
    }
  }
  dds_router_delete (router);
}

CU_Test (router_plugin, needs_type, .fini = test_fini, .timeout = 60)
{
  test_needs_type (TEST, TYPE_NONE);
}

CU_Test (router_plugin, needs_type_plugin, .fini = test_fini, .timeout = 60)
{
  test_needs_type ("<Plugin type=\"test_plugin\" mode=\"types\"/>", TYPE_PLUGIN);
}

CU_Test (router_plugin, needs_type_idl, .fini = test_fini, .timeout = 60)
{
  test_needs_type (TEST TYPES (IDL ("TestTypes.idl") IDL ("TestTypesNoTypeInfo.idl")), TYPE_IDL);
}

/* The name of the type differs from the one in the IDL file */
CU_Test (router_plugin, type_map, .fini = test_fini, .timeout = 60)
{
  struct test_type type = test_types[5];
  CU_ASSERT_STREQ_FATAL (type.name, "RouterTestNoTypeInfo::LongKey");
  dds_topic_descriptor_t desc = *type.desc;
  desc.m_typename = "Other::LongKey";
  type.desc = &desc;
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (TEST TYPES (
    "<TypeMap topic=\"mapped*\" type=\"RouterTestNoTypeInfo::LongKey\"/><TypeMap topic=\"*\" type=\"RouterTestNoTypeInfo::Keyless\"/>"
    IDL ("TestTypesNoTypeInfo.idl")), "<AddOne/>");
  const dds_entity_t wr = test_create_writer (app1, &type, "mapped/topic", NULL), wr_other = test_create_writer (app1, &type, "other", NULL);
  const dds_entity_t rd = test_create_reader (app2, &type, "mapped/topic", NULL), rd_other = test_create_reader (app2, &type, "other", NULL);
  test_wait_matched (rd, 1);
  test_wait_matched (rd_other, 1);
  write (&type, wr, 1, 10);
  write (&type, wr_other, 1, 10);
  test_expect (rd, &type, "1=11");
  test_expect (rd_other, &type, ""); /* a type that can't be right is not used */
  dds_router_delete (router);
}

static void apply (const struct test_type *type, dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value)
{
  const dds_return_t rc = type->apply (operation, wr, key, value);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

static void delete (dds_entity_t entity)
{
  const dds_return_t rc = dds_delete (entity);
  CU_ASSERT_EQ_FATAL (rc, 0);
}

/* Multiple inputs and outputs, data written by the processor, and retaining samples */
CU_Test (router_plugin, processor, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_processors (TEST STD,
    "<Sum name=\"p\"><Input name=\"1\" domains=\"src\" topic=\"a*\"/><Input name=\"2\" domains=\"src,dst\" topic=\"b\"/>"
      "<Output name=\"sum\" domain=\"src\" topic=\"sum\"><Partition><Prefix>${target.name}</Prefix></Partition></Output>"
      "<Output name=\"copy\" domain=\"dst\" topic=\"copy_${source.name}\"/></Sum>");
  /* the output can be in the same domain */
  const dds_entity_t rd_sum = test_create_reader (app1, type, "sum", "src");
  const dds_entity_t rd_copy = test_create_reader (app2, type, "copy_src", NULL), rd_copy_dst = test_create_reader (app2, type, "copy_dst", NULL);
  test_wait_matched (rd_sum, 1);
  const dds_entity_t wr_a = test_create_writer (app1, type, "a1", NULL);
  const dds_entity_t wr_b1 = test_create_writer (app1, type, "b", NULL), wr_b2 = test_create_writer (app2, type, "b", NULL);
  const dds_entity_t wr_c = test_create_writer (app1, type, "c", NULL);
  const dds_entity_t wr_other = test_create_writer (app1, &test_types[1], "a2", NULL);
  test_wait_matched (wr_a, 1);
  test_wait_matched (wr_b1, 1);
  test_wait_matched (wr_b2, 1);
  test_wait_matched (wr_other, 1);
  apply (type, dds_write, wr_a, 7, 1);
  test_expect (rd_sum, type, "1=1");
  apply (type, dds_write, wr_b1, 7, 10);
  test_expect (rd_sum, type, "2=11");
  apply (type, dds_write, wr_b2, 8, 100);
  test_expect (rd_sum, type, "2=111");
  apply (type, dds_write, wr_c, 7, 1000);
  apply (&test_types[1], dds_write, wr_other, 7, 1000);
  test_expect (rd_sum, type, "");
  apply (type, dds_dispose, wr_a, 7, 0);
  test_expect (rd_sum, type, "1!");
  test_expect (rd_copy, type, "");
  delete (wr_b1);
  test_wait_writer_lost (rd_copy, 1, 0);
  test_expect (rd_sum, type, "2?");
  test_expect (rd_copy, type, "7=10?");
  /* when stopping all source writers are lost */
  dds_router_delete (router);
  test_wait_writer_lost (rd_copy, 2, 0);
  test_wait_writer_lost (rd_copy_dst, 1, 0);
  test_expect (rd_copy, type, "7=1!");
  test_expect (rd_copy_dst, type, "8=100?");
}

static void sleep_period (void)
{
  dds_sleepfor (DDS_MSECS (1100));
}

/* Only the last sample of each instance is forwarded, and nothing is lost at the end */
CU_Test (router_plugin, latest, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_processors ("<Plugin type=\"std_processors\"/>" STD,
    "<Latest name=\"p\" period=\"1s\"><Input domains=\"src\" topic=\"*\"/><Output domain=\"dst\"/>"
      "<Output domain=\"dst\"><TopicRename prefix=\"x\"/></Output></Latest>");
  const dds_entity_t wr = test_create_writer (app1, type, "topic", NULL), wr2 = test_create_writer (app1, type, "topic", NULL);
  const dds_entity_t rd = test_create_reader (app2, type, "topic", NULL), rd_x = test_create_reader (app2, type, "xtopic", NULL);
  test_wait_matched (wr, 1);
  test_wait_matched (wr2, 1);
  const dds_time_t t_start = dds_time ();
  for (int32_t i = 1; i <= 100; i++)
  {
    apply (type, dds_write, wr, 1, i);
    apply (type, dds_write, wr, 2, 100 + i);
    apply (type, dds_write, wr2, 1, 200 + i);
    dds_sleepfor (DDS_MSECS (25));
  }
  sleep_period ();
  /* the number depends on when the period starts, and on how long the above really takes */
  const int n_max = (int) ((dds_time () - t_start) / DDS_SECS (1)) + 1;
  int n[3] = { 0, 0, 0 };
  int32_t last[3] = { 0, 0, 0 };
  void *samples[32] = { NULL };
  dds_sample_info_t si[32];
  const dds_return_t n_samples = dds_take (rd, samples, si, 32, 32);
  CU_ASSERT_GT_FATAL (n_samples, 0);
  for (dds_return_t i = 0; i < n_samples; i++)
  {
    uint32_t key;
    int32_t value;
    type->get (samples[i], &key, &value);
    CU_ASSERT_FATAL (key == 1 || key == 2);
    n[key]++;
    last[key] = value;
  }
  (void) dds_return_loan (rd, samples, n_samples);
  CU_ASSERT_FATAL (n[1] >= 3 && n[1] <= n_max && n[2] >= 3 && n[2] <= n_max);
  CU_ASSERT_FATAL (last[1] == 300 && last[2] == 200);
  const dds_return_t n_x = dds_take (rd_x, samples, si, 32, 32);
  CU_ASSERT_EQ_FATAL (n_x, n_samples);
  (void) dds_return_loan (rd_x, samples, n_x);

  /* without waiting for the end of the period */
  apply (type, dds_write, wr, 2, 1);
  apply (type, dds_dispose, wr, 2, 0);
  test_expect (rd, type, "2=1!");
  apply (type, dds_write, wr, 2, 2);
  apply (type, dds_write, wr, 2, 3);
  apply (type, dds_write, wr2, 3, 4);
  delete (wr);
  delete (wr2);
  test_wait_writer_lost (rd, 2, 0);
  test_expect (rd, type, "1? 2=3? 3=4?");
  dds_router_delete (router);
}

/* The writer of an output is alive for as long as the source writer is, even without any data */
CU_Test (router_plugin, processor_liveliness, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_processors ("<Plugin type=\"std_processors\"/>",
    "<Latest name=\"p\" period=\"10ms\"><Input domains=\"src\" topic=\"topic\"/><Output domain=\"dst\"/></Latest>");
  dds_qos_t *qos = test_create_qos ();
  dds_qset_liveliness (qos, DDS_LIVELINESS_MANUAL_BY_TOPIC, DDS_MSECS (500));
  const dds_entity_t wr = dds_create_writer (app1, dds_create_topic (app1, type->desc, "topic", NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (wr, 0);
  dds_delete_qos (qos);
  const dds_entity_t rd = test_create_reader (app2, type, "topic", NULL);
  test_wait_matched (wr, 1);
  apply (type, dds_write, wr, 1, 10);
  test_wait_writer_lost (rd, 1, 1);
  dds_liveliness_changed_status_t st;
  for (int i = 0; i < 15; i++)
  {
    dds_return_t rc = dds_assert_liveliness (wr);
    CU_ASSERT_EQ_FATAL (rc, 0);
    dds_sleepfor (DDS_MSECS (100));
    rc = dds_get_liveliness_changed_status (rd, &st);
    CU_ASSERT_EQ_FATAL (rc, 0);
    CU_ASSERT_FATAL (st.alive_count == 1 && st.not_alive_count == 0);
  }
  test_expect (rd, type, "1=10");
  /* now it isn't asserted anymore */
  test_wait_writer_lost (rd, 1, 0);
  test_expect (rd, type, "1?");
  dds_router_delete (router);
}

/* The example of a processor */
CU_Test (router_plugin, aggregate, .fini = test_fini, .timeout = 60)
{
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_processors ("<Plugin type=\"fleet_summary\"/>",
    "<FleetSummary name=\"p\" period=\"50ms\"><Input domains=\"src\" topic=\"status\"/><Output domain=\"dst\" topic=\"summary\"/></FleetSummary>");
  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t rd = dds_create_reader (app2, dds_create_topic (app2, &Fleet_Summary_desc, "summary", NULL, NULL), NULL, NULL);
  dds_entity_t wrs[2];
  for (int i = 0; i < 2; i++)
    wrs[i] = dds_create_writer (app1, dds_create_topic (app1, &Fleet_Status_desc, "status", NULL, NULL), qos, NULL);
  dds_delete_qos (qos);
  static const struct { uint32_t robots; float min_battery; } expected[] = { { 1, 50 }, { 2, 20 }, { 1, 50 } };
  for (size_t i = 0; i < sizeof (expected) / sizeof (expected[0]); i++)
  {
    if (i < 2)
    {
      const dds_return_t rc = dds_write (wrs[i], &(Fleet_Status) { .robot = (uint32_t) i, .battery = i ? 20 : 50 });
      CU_ASSERT_EQ_FATAL (rc, 0);
    }
    else
      delete (wrs[1]);
    const dds_time_t t_end = dds_time () + TEST_TIMEOUT;
    Fleet_Summary summary = { 0, 0 };
    while ((summary.robots != expected[i].robots || summary.min_battery != expected[i].min_battery) && dds_time () < t_end)
    {
      void *sample = &summary;
      dds_sample_info_t si;
      (void) dds_take (rd, &sample, &si, 1, 1);
      dds_sleepfor (DDS_MSECS (10));
    }
    CU_ASSERT_FATAL (summary.robots == expected[i].robots && summary.min_battery == expected[i].min_battery);
  }
  dds_router_delete (router);
}

CU_Test (router_plugin, wake, .fini = test_fini, .timeout = 60)
{
  const dds_entity_t app2 = test_create_participant (2);
  const dds_entity_t rd = dds_create_reader (app2, dds_create_topic (app2, &RouterTest_Keyed_desc, "out", NULL, NULL), NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  dds_router_t *router = start_processors (TEST, "<Wake name=\"p\"><Output domain=\"dst\" topic=\"out\"/></Wake>");
  int32_t value = 0;
  const dds_time_t t_end = dds_time () + 2 * TEST_TIMEOUT;
  while (value < 100 && dds_time () < t_end)
  {
    RouterTest_Keyed data;
    void *sample = &data;
    dds_sample_info_t si;
    if (dds_take (rd, &sample, &si, 1, 1) != 1)
      dds_sleepfor (DDS_MSECS (1));
    else if (si.valid_data)
    {
      CU_ASSERT_GEQ_FATAL (data.value, value);
      value = data.value;
    }
  }
  CU_ASSERT_EQ_FATAL (value, 100);
  dds_router_delete (router);
}

CU_Test (router_plugin, start_fails)
{
  dds_router_t *router;
  char *config = create_processors_config (TEST, "<Wake name=\"p\" fail=\"1\"><Output domain=\"dst\" topic=\"out\"/></Wake>");
  dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK); /* isn't started yet */
  ddsrt_free (config);
  rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_NO_CONNECTION);
  dds_router_delete (router);
}

static char messages[4096];

static void collect_messages (void *arg, const dds_log_data_t *data)
{
  (void) arg;
  const size_t len = strlen (messages);
  (void) snprintf (messages + len, sizeof (messages) - len, "%.*s", (int) data->size, data->message);
}

/* On macOS the address sanitizer doesn't notice that a library is unloaded. When another one is loaded at
   the same address it reports valid accesses to the global variables of the latter. */
static void keep_plugins_loaded (void)
{
#if defined (__APPLE__)
  static const char *names[] = { "librouter_std_processors.dylib", "librouter_std_transforms.dylib", "librouter_test_plugin.dylib" };
  for (size_t i = 0; i < sizeof (names) / sizeof (names[0]); i++)
  {
    const void *lib = dlopen (names[i], RTLD_NOW | RTLD_LOCAL);
    CU_ASSERT_NEQ_FATAL (lib, NULL);
  }
#endif
}

/* All of these are found without starting the router */
CU_Test (router_plugin, errors, .init = keep_plugins_loaded)
{
#define ROUTE(components) "<Route name=\"r\" from=\"src\" to=\"dst\">" components "</Route>"
#define PROCESSOR(xml) ROUTE ("") "</Routes><Processors>" xml "</Processors><Routes>"
#define PROC "<Plugin type=\"std_processors\"/>"
#define MESH(components) "<Mesh name=\"r\" domains=\"src,dst\">" components "</Mesh>"
  static const struct { const char *plugins, *routes, *error; } tests[] = {
    { "", ROUTE ("<TopicRename prefix=\"x\"/>"), "TopicRename: unknown component" },
    { "<Plugin/>", ROUTE (""), "requires an attribute \"type\"" },
    { "<Plugin type=\"a-b\"/>", ROUTE (""), "requires an attribute \"type\"" },
    { "<Plugin type=\"nonexistent\"/>", ROUTE (""), "can't load plugin \"nonexistent\"" },
    { "<Plugin type=\"x\" library=\"nonexistent.so\"/>", ROUTE (""), "can't load plugin \"x\"" },
    { "<Plugin type=\"test_plugin\" mode=\"refuse\"/>", ROUTE (""), "plugin \"test_plugin\" failed" },
    { "<Plugin type=\"test_plugin\" mode=\"unknown_flag\"/>", ROUTE (""), "requires a newer version of the router" },
    { "<Plugin type=\"test_plugin\" mode=\"duplicate_type\"/>", ROUTE (""), "there already is a type with name \"RouterTest::Keyed\"" },
    { TYPES ("<Idl/>"), ROUTE (""), "Idl: requires an attribute \"file\"" },
    { TYPES ("<Idl file=\"nonexistent.idl\"/>"), ROUTE (""), "Idl: invalid file" },
    { TYPES ("<Idl file=\"nonexistent.idl\"/>"), ROUTE (""), "nonexistent.idl: can't find file" },
    { TYPES ("<TypeMap topic=\"t\"/>"), ROUTE (""), "TypeMap: requires attributes" },
    { TYPES (IDL ("TestTypes.idl") "<TypeMap topic=\"t\" type=\"X\"/>"), ROUTE (""), "contains type \"X\"" },
    { "<Plugin type=\"test_plugin\" mode=\"types\"/>" TYPES (IDL ("TestTypesNoTypeInfo.idl")), ROUTE (""), "there already is a different type with name \"RouterTestNoTypeInfo::Keyed\"" },
    { STD STD, ROUTE (""), "there already is a component with name \"TopicRename\"" },
    { "<Plugin type=\"std_transforms\" foo=\"1\"/>", ROUTE (""), "unknown attribute \"foo\"" },
    { STD, MESH ("<TopicRename prefix=\"x\"/>"), "TopicRename: not allowed in a mesh" },
    { STD, ROUTE ("<TopicRename/>"), "requires at least one of the attributes" },
    { STD, ROUTE ("<TopicRename foo=\"x\"/>"), "unknown attribute \"foo\"" },
    { STD, ROUTE ("<TopicRename match=\"a*\" replace=\"\\2\"/>"), "refers to a '*' that doesn't exist" },
    { STD, ROUTE ("<TopicRename prefix=\"${source.foo}\"/>"), "unknown variable ${source.foo}" },
    { STD, ROUTE ("<Partition/>"), "requires at least one of the elements" },
    { STD, ROUTE ("<Partition><Foo/></Partition>"), "unknown element \"Foo\"" },
    { STD, ROUTE ("<Partition unmatched=\"x\"><Prefix>a</Prefix></Partition>"), "must be \"keep\" or \"drop\"" },
    { STD, ROUTE ("<Partition unmatched=\"drop\"><Prefix>a</Prefix></Partition>"), "requires a \"Map\"" },
    { STD, ROUTE ("<Partition><Map from=\"a\"/></Partition>"), "requires attributes \"from\" and \"to\"" },
    { STD, ROUTE ("<Partition><Prefix>a</Prefix><Prefix>b</Prefix></Partition>"), "specified more than once" },
    { STD, ROUTE ("<Qos><Foo/></Qos>"), "unknown element \"Foo\"" },
    { STD, ROUTE ("<Qos><History kind=\"keep_some\"/></Qos>"), "History: invalid value" },
    { STD, ROUTE ("<Qos><History depth=\"0\"/></Qos>"), "History: invalid number" },
    { STD, ROUTE ("<Qos><Lifespan duration=\"5\"/></Qos>"), "Lifespan: invalid duration" },
    { STD, ROUTE ("<Qos><Lifespan duration=\"5 parsecs\"/></Qos>"), "Lifespan: invalid duration" },
    { STD, ROUTE ("<Qos><Reliability kind=\"x\" max_blocking_time=\"1s\"/></Qos>"), "Reliability: invalid value" },
    { "", PROCESSOR ("<X name=\"p\"/>"), "X: unknown processor" },
    { TEST, PROCESSOR ("<AddOne name=\"p\"/>"), "AddOne: unknown processor" },
    { TEST, ROUTE ("<Sum/>"), "Sum: unknown component" },
    { TEST, PROCESSOR ("<Sum name=\"p\"/>"), "Sum: no sum" },
    { TEST, PROCESSOR ("<Sum name=\"p\"><Output name=\"sum\" domain=\"dst\"/></Sum>"), "Output: requires an attribute \"topic\"" },
    { TEST, PROCESSOR ("<Sum name=\"p\"><Output name=\"sum\" domain=\"dst\" topic=\"t\"><AddOne/></Output></Sum>"), "AddOne: not allowed in an output" },
    { PROC, PROCESSOR ("<Latest name=\"p\"/>"), "requires an attribute \"period\"" },
    { PROC, PROCESSOR ("<Latest name=\"p\" period=\"0s\"/>"), "requires an attribute \"period\"" },
    { PROC, PROCESSOR ("<Latest name=\"p\" period=\"1s\"/>"), "requires at least one \"Output\"" }
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char *config = create_config (tests[i].plugins, tests[i].routes);
    dds_router_t *router = NULL;
    messages[0] = 0;
    dds_set_log_sink (collect_messages, NULL);
    const dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
    dds_set_log_sink (NULL, NULL);
    ddsrt_free (config);
    if (rc == DDS_RETCODE_OK || strstr (messages, tests[i].error) == NULL)
      printf ("expected \"%s\", got \"%s\"\n", tests[i].error, messages);
    CU_ASSERT_LT_FATAL (rc, 0);
    CU_ASSERT_FATAL (strstr (messages, tests[i].error) != NULL);
  }
}

CU_Test (router_plugin, environment, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_return_t rc = ddsrt_setenv ("ROUTER_TEST_PREFIX", "env");
  CU_ASSERT_EQ_FATAL (rc, 0);
  dds_router_t *router = start_router (STD, "<TopicRename prefix=\"${ROUTER_TEST_PREFIX}/${target.name}/${ROUTER_TEST_UNSET:-y}/\"/>");
  rc = ddsrt_unsetenv ("ROUTER_TEST_PREFIX");
  CU_ASSERT_EQ_FATAL (rc, 0);
  const dds_entity_t wr = test_create_writer (app1, type, "topic", NULL);
  const dds_entity_t rd = test_create_reader (app2, type, "env/dst/y/topic", NULL);
  test_wait_matched (rd, 1);
  write (type, wr, 1, 10);
  test_expect (rd, type, "1=10");
  dds_router_delete (router);
}
