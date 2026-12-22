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

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/router/router.h"

#include "TestTypes.h"
#include "test_common.h"

#define N_DOMAINS 4

/* Creates and starts a router with domains "d1" to "d4", which are the wire domains 1 to 4 */
static dds_router_t *start_router (const char *routes)
{
  char *sources[N_DOMAINS + 1];
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    char *config = test_domain_config (i + 1);
    /* the ids must not be those of the participants in the test */
    (void) ddsrt_asprintf (&sources[i], "<CycloneDDSRouter><Domains><Domain name=\"d%u\" id=\"%u\">%s</Domain></Domains></CycloneDDSRouter>", i + 1, 101 + i, config);
    ddsrt_free (config);
  }
  (void) ddsrt_asprintf (&sources[N_DOMAINS], "<CycloneDDSRouter><Routes>%s</Routes></CycloneDDSRouter>", routes);
  dds_router_t *router;
  dds_return_t rc = dds_router_create (&router, N_DOMAINS + 1, (const char * const *) sources);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  for (uint32_t i = 0; i <= N_DOMAINS; i++)
    ddsrt_free (sources[i]);
  rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return router;
}

/* 1 to 2 and 3 for some of the topics, these to 4 for all */
CU_Test (router_router, routes, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  dds_entity_t rd[N_DOMAINS], rd_excluded[N_DOMAINS];
  for (uint32_t i = 0; i < N_DOMAINS; i++)
  {
    const dds_entity_t pp = test_create_participant (i + 1);
    rd[i] = test_create_reader (pp, type, "rt/topic", "p");
    rd_excluded[i] = test_create_reader (pp, type, "rt/debug", "p");
  }
  dds_router_t *router = start_router (
    "<Route name=\"out\" from=\"d1\" to=\"d2,d3\"><Include topic=\"rt/*\"/><Exclude topic=\"*debug\"/></Route>"
    "<Route name=\"in\" from=\"d2,d3\" to=\"d4\"/>");
  dds_return_t rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_PRECONDITION_NOT_MET);

  /* test participants have a domain each, the writer is separate from the reader */
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  const dds_entity_t wr1 = test_create_writer (app1, type, "rt/topic", "p");
  const dds_entity_t wr1_excluded = test_create_writer (app1, type, "rt/debug", "p");
  const dds_entity_t wr2 = test_create_writer (app2, type, "rt/topic", "p");
  const dds_entity_t wr2_excluded = test_create_writer (app2, type, "rt/debug", "p");
  test_wait_matched (rd[0], 1);
  test_wait_matched (rd[1], 2);
  test_wait_matched (rd[2], 1);
  test_wait_matched (rd[3], 1);
  test_wait_matched (rd_excluded[3], 1);

  rc = type->apply (dds_write, wr1, 1, 10);
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = type->apply (dds_write, wr1_excluded, 1, 11);
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = type->apply (dds_write, wr2, 2, 20);
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = type->apply (dds_write, wr2_excluded, 2, 21);
  CU_ASSERT_EQ_FATAL (rc, 0);
  test_expect (rd[0], type, "1=10");
  test_expect (rd[1], type, "1=10 2=20");
  test_expect (rd[2], type, "1=10");
  test_expect (rd[3], type, "2=20");
  test_expect (rd_excluded[0], type, "1=11");
  test_expect (rd_excluded[1], type, "2=21");
  test_expect (rd_excluded[2], type, "");
  test_expect (rd_excluded[3], type, "2=21");
  dds_router_delete (router);
}

CU_Test (router_router, mesh_restart, .fini = test_fini, .timeout = 60)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t wr = test_create_writer (test_create_participant (2), type, "topic", NULL);
  dds_entity_t rd[N_DOMAINS];
  for (uint32_t i = 0; i < N_DOMAINS; i++)
    rd[i] = test_create_reader (test_create_participant (i + 1), type, "topic", NULL);
  dds_router_t *router = start_router ("<Mesh name=\"all\" domains=\"d1,d2,d3,d4\"/>");
  for (int32_t round = 1; round <= 2; round++)
  {
    char *expected;
    (void) ddsrt_asprintf (&expected, "%d=%d", (int) round, (int) round);
    for (uint32_t i = 0; i < N_DOMAINS; i++)
      test_wait_matched (rd[i], 1);
    dds_return_t rc = type->apply (dds_write, wr, (uint32_t) round, round);
    CU_ASSERT_EQ_FATAL (rc, 0);
    for (uint32_t i = 0; i < N_DOMAINS; i++)
    {
      /* the source writer still having the data of the first round it arrives again after a restart */
      test_expect (rd[i], type, (round == 1 || i == 1) ? expected : "1=1 2=2");
    }
    ddsrt_free (expected);
    if (round == 1)
    {
      dds_router_stop (router);
      for (uint32_t i = 0; i < N_DOMAINS; i++)
      {
        test_wait_matched (rd[i], i == 1);
        test_expect (rd[i], type, i == 1 ? "" : "1?");
      }
      rc = dds_router_start (router);
      CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
    }
  }
  dds_router_delete (router);
}

/* An error while starting leaves nothing behind */
CU_Test (router_router, start_fails, .fini = test_fini, .timeout = 30)
{
  const char *source =
    "<CycloneDDSRouter>"
      "<Domains><Domain name=\"a\" id=\"101\"/><Domain name=\"b\" id=\"102\"><CycloneDDS><Nonsense/></CycloneDDS></Domain></Domains>"
      "<Routes><Route name=\"r\" from=\"a\" to=\"b\"/></Routes>"
    "</CycloneDDSRouter>";
  dds_router_t *router;
  dds_return_t rc = dds_router_create (&router, 1, &source);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  rc = dds_router_start (router);
  CU_ASSERT_LT_FATAL (rc, 0);
  const dds_entity_t dom = dds_create_domain (101, "");
  CU_ASSERT_GT_FATAL (dom, 0);
  dds_router_delete (router);
}
