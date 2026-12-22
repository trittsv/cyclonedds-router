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

#include "dds/ddsrt/environ.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/router/router.h"

#include "TestTypes.h"
#include "test_common.h"

/* These use the router the way an application does: plugins use the functions exported by the shared
   library, so the router has to be the one in that library as well. */

#define STD "<Plugin type=\"std_transforms\"/>"
#define TEST "<Plugin type=\"test_plugin\"/>"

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

/* A single route from wire domain 1 to 2 */
static dds_router_t *start_router (const char *plugins, const char *components)
{
  char *route;
  (void) ddsrt_asprintf (&route, "<Route name=\"r\" from=\"src\" to=\"dst\">%s</Route>", components);
  char *config = create_config (plugins, route);
  dds_router_t *router;
  dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  ddsrt_free (config);
  ddsrt_free (route);
  rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return router;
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
CU_Test (router_plugin, needs_type, .fini = test_fini, .timeout = 60)
{
  for (int register_types = 0; register_types <= 1; register_types++)
  {
    if (register_types)
      test_fini (); /* else the types would already be known */
    const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
    dds_router_t *router = start_router (register_types ? "<Plugin type=\"test_plugin\" mode=\"types\"/>" : TEST, "<DropOdd/>");
    for (size_t i = 0; i < test_types_count; i++)
    {
      const struct test_type *type = &test_types[i];
      const bool known = type->has_type_info || (register_types && type->has_key);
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
}

static char messages[4096];

static void collect_messages (void *arg, const dds_log_data_t *data)
{
  (void) arg;
  const size_t len = strlen (messages);
  (void) snprintf (messages + len, sizeof (messages) - len, "%.*s", (int) data->size, data->message);
}

/* All of these are found without starting the router */
CU_Test (router_plugin, errors)
{
#define ROUTE(components) "<Route name=\"r\" from=\"src\" to=\"dst\">" components "</Route>"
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
    { STD, ROUTE ("<Qos><Lifespan duration=\"5 parsecs\"/></Qos>"), "Lifespan: invalid duration" }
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
