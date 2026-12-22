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
#include "dds/ddsrt/log.h"

#include "dds__router_config.h"
#include "test_common.h"

#define DOMAINS "<Domains><Domain name=\"a\" id=\"1\"/><Domain name=\"b\" id=\"2\"/><Domain name=\"c\" id=\"3\"/></Domains>"
#define CONFIG(content) "<CycloneDDSRouter>" content "</CycloneDDSRouter>"
#define ROUTES(content) CONFIG (DOMAINS "<Routes>" content "</Routes>")

static struct dds__router_config read_config (const char *source)
{
  struct dds__router_config config;
  const dds_return_t rc = dds__router_config_init (&config, 1, &source);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return config;
}

static char last_error[1024];
static uint32_t n_errors;

static void log_error (void *arg, const dds_log_data_t *data)
{
  (void) arg;
  (void) snprintf (last_error, sizeof (last_error), "%.*s", (int) data->size, data->message);
  n_errors++;
}

/* There must be exactly one message */
static void expect_error (uint32_t n_sources, const char * const *sources, const char *expected)
{
  struct dds__router_config config;
  n_errors = 0;
  last_error[0] = 0;
  dds_set_log_sink (log_error, NULL);
  const dds_return_t rc = dds__router_config_init (&config, n_sources, sources);
  dds_set_log_sink (NULL, NULL);
  if (rc != DDS_RETCODE_BAD_PARAMETER || n_errors != 1 || strstr (last_error, expected) == NULL)
    printf ("expected \"%s\", got \"%s\"\n", expected, last_error);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_BAD_PARAMETER);
  CU_ASSERT_EQ_FATAL (n_errors, 1);
  CU_ASSERT_FATAL (strstr (last_error, expected) != NULL);
}

CU_Test (router_config, complete)
{
  struct dds__router_config config = read_config (CONFIG (
    "<!-- comment -->"
    "<Domains><Domain name=\"d3\" id=\"3\"/><Domain id=\"4\" name=\"d4\"/><Domain name=\"d5\" id=\"5\"/></Domains>"
    "<Routes>"
      "<Route name=\"fanout\" from=\"d3\" to=\"d4, d5\" queue=\"256\" overflow=\"drop-newest\">"
        "<Include topic=\"rt/*\"/><Include topic=\"x\"/><Exclude topic=\"rt/debug*\"/>"
      "</Route>"
      "<Mesh name=\"sites\" domains=\"d3,d4,d5\"/>"
    "</Routes>"));
  CU_ASSERT_EQ_FATAL (config.n_domains, 3);
  CU_ASSERT_STREQ (config.domains[1].name, "d4");
  CU_ASSERT_EQ (config.domains[1].id, 4);
  CU_ASSERT_STREQ (config.domains[1].cyclonedds, "");
  CU_ASSERT_EQ_FATAL (config.n_routes, 2);

  const struct dds__router_config_route *r = &config.routes[0];
  CU_ASSERT_STREQ (r->name, "fanout");
  CU_ASSERT_FATAL (!r->mesh && r->from.n == 1 && r->from.idx[0] == 0);
  CU_ASSERT_FATAL (r->to.n == 2 && r->to.idx[0] == 1 && r->to.idx[1] == 2);
  CU_ASSERT_EQ (r->queue, 256);
  CU_ASSERT_EQ (r->overflow, DDS__ROUTER_OVERFLOW_DROP_NEWEST);
  CU_ASSERT_FATAL (dds__router_config_route_accepts (r, "rt/a"));
  CU_ASSERT_FATAL (dds__router_config_route_accepts (r, "x"));
  CU_ASSERT_FATAL (!dds__router_config_route_accepts (r, "xy"));
  CU_ASSERT_FATAL (!dds__router_config_route_accepts (r, "rt/debug1"));

  r = &config.routes[1];
  CU_ASSERT_FATAL (r->mesh && r->from.n == 3 && r->to.n == 3);
  CU_ASSERT_EQ (r->overflow, DDS__ROUTER_OVERFLOW_DROP_OLDEST);
  CU_ASSERT_FATAL (dds__router_config_route_accepts (r, "anything"));
  dds__router_config_fini (&config);
}

/* The configuration for Cyclone is passed on as it is */
CU_Test (router_config, embedded)
{
  struct dds__router_config config = read_config (CONFIG (
    "<Domains>"
      "<Domain name=\"a\" id=\"1\"><CycloneDDS><Domain Id=\"any\">\n"
        "<Discovery><Tag>${X} &lt;&amp;</Tag><Peers><Peer address=\"&quot;x\"/></Peers></Discovery>"
      "</Domain></CycloneDDS></Domain>"
      "<Domain name=\"b\" id=\"2\" config=\"file://b.xml\"/>"
      "<Domain name=\"c\" id=\"3\" config=\"c.xml\"><CycloneDDS/></Domain>"
    "</Domains>"
    "<Routes><Route name=\"r\" from=\"a\" to=\"b\"/></Routes>"));
  CU_ASSERT_STREQ (config.domains[0].cyclonedds,
    "<CycloneDDS><Domain Id=\"any\"><Discovery><Tag>${X} &lt;&amp;</Tag><Peers><Peer address=\"&quot;x\"></Peer></Peers></Discovery></Domain></CycloneDDS>");
  CU_ASSERT_STREQ (config.domains[1].cyclonedds, "file://b.xml");
  CU_ASSERT_STREQ (config.domains[2].cyclonedds, "c.xml,<CycloneDDS></CycloneDDS>");
  dds__router_config_fini (&config);
}

CU_Test (router_config, variables)
{
  dds_return_t rc = ddsrt_setenv ("ROUTER_TEST_ID", "7");
  CU_ASSERT_EQ_FATAL (rc, 0);
  struct dds__router_config config = read_config (CONFIG (
    "<Domains><Domain name=\"a\" id=\"${ROUTER_TEST_ID}\"/><Domain name=\"b\" id=\"${ROUTER_TEST_UNSET:-8}\"/></Domains>"
    "<Routes><Route name=\"r\" from=\"a\" to=\"b\"><Include topic=\"robot${ROUTER_TEST_ID}/*\"/></Route></Routes>"));
  rc = ddsrt_unsetenv ("ROUTER_TEST_ID");
  CU_ASSERT_EQ_FATAL (rc, 0);
  CU_ASSERT_EQ (config.domains[0].id, 7);
  CU_ASSERT_EQ (config.domains[1].id, 8);
  CU_ASSERT_FATAL (dds__router_config_route_accepts (&config.routes[0], "robot7/x"));
  dds__router_config_fini (&config);
}

/* The order doesn't matter */
CU_Test (router_config, multiple_sources)
{
  const char *sources[] = { CONFIG ("<Routes><Route name=\"r\" from=\"a\" to=\"c\"/></Routes>"), CONFIG (DOMAINS) };
  struct dds__router_config config;
  const dds_return_t rc = dds__router_config_init (&config, 2, sources);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  CU_ASSERT_FATAL (config.n_routes == 1 && config.routes[0].from.idx[0] == 0 && config.routes[0].to.idx[0] == 2);
  dds__router_config_fini (&config);

  const char *twice[] = { CONFIG (DOMAINS), CONFIG (DOMAINS) };
  expect_error (2, twice, "there already is a domain with name \"a\"");
}

CU_Test (router_config, patterns)
{
  static const struct { const char *pattern, *str; bool match; } tests[] = {
    { "", "", true }, { "", "a", false }, { "*", "", true }, { "*", "abc", true }, { "a", "a", true }, { "a", "b", false },
    { "a", "ab", false }, { "ab", "a", false }, { "a*", "a", true }, { "a*", "ba", false }, { "*a", "bab", false },
    { "*a", "baba", true }, { "a?c", "abc", true }, { "a?c", "ac", false }, { "a*b*c", "aXbXbXc", true },
    { "a*b*c", "aXcXb", false }, { "*ab", "aab", true }, { "rt/*/x", "rt/a/b/x", true }, { "**", "a", true }, { "?*", "", false }
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char *pattern = (char *) tests[i].pattern;
    struct dds__router_config_route route;
    memset (&route, 0, sizeof (route));
    route.include.n = 1;
    route.include.strs = &pattern;
    const bool match = dds__router_config_route_accepts (&route, tests[i].str);
    if (match != tests[i].match)
      printf ("\"%s\" for \"%s\"\n", tests[i].pattern, tests[i].str);
    CU_ASSERT_EQ (match, tests[i].match);
  }
}

#define PROCESSOR(xml) CONFIG (DOMAINS "<Processors>" xml "</Processors>")

CU_Test (router_config, processors)
{
  const char *source = PROCESSOR ("<X name=\"p\"><Other/><Input name=\"i\" domains=\"c,a\" topic=\"t*\" queue=\"5\" overflow=\"drop-newest\"/>"
    "<Input domains=\"b\" topic=\"u\"/><Output domain=\"b\"/><Output name=\"o\" domain=\"a\" topic=\"v\"><Y/></Output></X><Z name=\"q\"/>");
  struct dds__router_config config;
  const dds_return_t rc = dds__router_config_init (&config, 1, &source);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  CU_ASSERT_FATAL (config.n_routes == 0 && config.n_processors == 2);
  const struct dds__router_config_processor *p = &config.processors[0];
  CU_ASSERT_STREQ_FATAL (p->name, "p");
  CU_ASSERT_FATAL (p->n_inputs == 2 && p->n_outputs == 2);
  CU_ASSERT_STREQ_FATAL (p->inputs[0].name, "i");
  CU_ASSERT_STREQ_FATAL (p->inputs[0].topic, "t*");
  CU_ASSERT_FATAL (p->inputs[0].domains.n == 2 && p->inputs[0].domains.idx[0] == 2 && p->inputs[0].domains.idx[1] == 0);
  CU_ASSERT_FATAL (p->inputs[0].queue == 5 && p->inputs[0].overflow == DDS__ROUTER_OVERFLOW_DROP_NEWEST);
  CU_ASSERT_STREQ_FATAL (p->inputs[1].name, "");
  CU_ASSERT_FATAL (p->outputs[0].domain == 1 && p->outputs[0].topic == NULL);
  CU_ASSERT_FATAL (p->outputs[1].domain == 0 && p->outputs[1].elem->n_children == 1);
  CU_ASSERT_STREQ_FATAL (p->outputs[1].topic, "v");
  CU_ASSERT_FATAL (config.processors[1].n_inputs == 0 && config.processors[1].n_outputs == 0);
  dds__router_config_fini (&config);
}

CU_Test (router_config, errors)
{
  static const struct { const char *source, *error; } tests[] = {
    { "nonexistent.xml", "nonexistent.xml: can't open" },
    { "file://nonexistent.xml", "nonexistent.xml: can't open" },
    { "<Other/>", "root element is \"Other\" instead of \"CycloneDDSRouter\"" },
    { "<CycloneDDSRouter/>", "no domains, routes, processors, types or plugins" },
    { "<CycloneDDSRouter>\n<Domains>\n</Routes></CycloneDDSRouter>", "command line:3: " },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\"/>") "<X/>", "unexpected content after the root element" },
    { CONFIG (DOMAINS), "no routes" },
    { CONFIG (DOMAINS "text"), "command line:1: " },
    { CONFIG ("<Domains>text</Domains>"), "unexpected text in \"Domains\"" },
    { CONFIG ("\n\n<Foo/>"), "command line:3: unknown element \"Foo\" in \"CycloneDDSRouter\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\">text</Route>"), "unexpected text in \"Route\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\"><X></Route>"), "mismatch" },
    { CONFIG ("<Plugins><Foo/></Plugins>"), "unknown element \"Foo\" in \"Plugins\"" },
    { CONFIG ("<Types><Foo/></Types>"), "unknown element \"Foo\" in \"Types\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\" foo=\"1\"/>"), "unknown attribute \"foo\" of \"Route\"" },
    { ROUTES ("<Mesh name=\"r\" from=\"a\"/>"), "unknown attribute \"from\" of \"Mesh\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\"/>"), "\"Route\" requires attributes" },
    { ROUTES ("<Mesh name=\"r\"/>"), "\"Mesh\" requires attributes" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\" queue=\"0\"/>"), "invalid value \"0\" for attribute \"queue\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\" queue=\"1x\"/>"), "invalid value \"1x\" for attribute \"queue\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\" overflow=\"block\"/>"), "invalid value \"block\" for attribute \"overflow\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"d\"/>"), "route \"r\": unknown domain \"d\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\",b\"/>"), "route \"r\": unknown domain \"\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b c\"/>"), "route \"r\": unknown domain \"b c\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b,b\"/>"), "route \"r\": domain \"b\" is listed twice" },
    { ROUTES ("<Route name=\"r\" from=\"a,b\" to=\"b,c\"/>"), "route \"r\": domain \"b\" is both source and target" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\"/><Mesh name=\"r\" domains=\"a,b\"/>"), "there already is a route with name \"r\"" },
    { ROUTES ("<Mesh name=\"m\" domains=\"a\"/>"), "mesh \"m\" has only one domain" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\"><Include/></Route>"), "\"Include\" requires attribute \"topic\"" },
    { ROUTES ("<Route name=\"r\" from=\"a\" to=\"b\"><Exclude topic=\"\"/></Route>"), "invalid value \"\" for attribute \"topic\"" },
    { PROCESSOR ("<X/>"), "X: requires an attribute \"name\"" },
    { PROCESSOR ("<X name=\"p\"/><Y name=\"p\"/>"), "there already is a processor with name \"p\"" },
    { PROCESSOR ("<X name=\"p\"><Input domains=\"a\"/></X>"), "Input: requires attributes" },
    { PROCESSOR ("<X name=\"p\"><Input domains=\"a,d\" topic=\"t\"/></X>"), "processor \"p\": unknown domain \"d\"" },
    { PROCESSOR ("<X name=\"p\"><Input domains=\"a\" topic=\"t\" queue=\"0\"/></X>"), "Input: invalid value" },
    { PROCESSOR ("<X name=\"p\"><Input domains=\"a\" topic=\"t\" foo=\"0\"/></X>"), "unknown attribute \"foo\" of \"Input\"" },
    { PROCESSOR ("<X name=\"p\"><Output topic=\"t\"/></X>"), "Output: requires an attribute \"domain\"" },
    { PROCESSOR ("<X name=\"p\"><Output domain=\"d\"/></X>"), "processor \"p\": unknown domain \"d\"" },
    { PROCESSOR ("<X name=\"p\"><Output domain=\"a\" foo=\"0\"/></X>"), "unknown attribute \"foo\" of \"Output\"" },
    { PROCESSOR ("<X name=\"p\"><Output name=\"o\" domain=\"a\"/><Output name=\"o\" domain=\"b\"/></X>"), "there already is an output with this name" },
    { CONFIG ("<Domains><Domain name=\"a\"/></Domains>"), "\"Domain\" requires attributes" },
    { CONFIG ("<Domains><Domain id=\"1\"/></Domains>"), "\"Domain\" requires attributes" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"-1\"/></Domains>"), "invalid value \"-1\" for attribute \"id\"" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"4294967295\"/></Domains>"), "invalid value \"4294967295\" for attribute \"id\"" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"${ROUTER_TEST_UNSET}\"/></Domains>"), "invalid value \"\" for attribute \"id\"" },
    { CONFIG ("<Domains><Domain name=\"a b\" id=\"1\"/></Domains>"), "contains a comma or white space" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"1\"/><Domain name=\"b\" id=\"1\"/></Domains>"), "domains \"a\" and \"b\" have the same id" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"1\"><CycloneDDS/><CycloneDDS/></Domain></Domains>"), "more than one \"CycloneDDS\"" },
    { CONFIG ("<Domains><Domain name=\"a\" id=\"1\"><CycloneDDS><Domain></CycloneDDS></Domain></Domains>"), "mismatch" }
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
    expect_error (1, &tests[i].source, tests[i].error);
}
