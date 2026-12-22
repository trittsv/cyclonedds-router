// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Tests for the test harness itself: the tests of the router depend on these properties */

#include "test_common.h"

static void check_type_info (const struct test_type *type, dds_entity_t rd)
{
  dds_instance_handle_t wrih;
  const dds_return_t n = dds_get_matched_publications (rd, &wrih, 1);
  CU_ASSERT_EQ_FATAL (n, 1);
  dds_builtintopic_endpoint_t *ep = dds_get_matched_publication_data (rd, wrih);
  CU_ASSERT_NEQ_FATAL (ep, NULL);
  const dds_typeinfo_t *type_info = NULL;
  const dds_return_t rc = dds_builtintopic_get_endpoint_type_info (ep, &type_info);
  CU_ASSERT_EQ_FATAL (rc, 0);
  CU_ASSERT_EQ (type_info != NULL, type->has_type_info);
  dds_builtintopic_free_endpoint (ep);
}

/* Participants with the same wire domain communicate for all types, including instance states,
   and the types without type information really don't publish it */
CU_Test (router_harness, communication, .fini = test_fini, .timeout = 60)
{
  const dds_entity_t pp_wr = test_create_participant (1);
  const dds_entity_t pp_rd = test_create_participant (1);
  for (size_t i = 0; i < test_types_count; i++)
  {
    const struct test_type *type = &test_types[i];
    const dds_entity_t wr = test_create_writer (pp_wr, type, type->name, "p");
    const dds_entity_t rd = test_create_reader (pp_rd, type, type->name, "p");
    test_wait_matched (wr, 1);
    test_wait_matched (rd, 1);
    check_type_info (type, rd);

    const uint32_t k = type->has_key ? 3 : 0;
    dds_return_t rc = type->apply (dds_write, wr, k, 10);
    CU_ASSERT_EQ_FATAL (rc, 0);
    rc = type->apply (dds_write, wr, k, 11);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, type->has_key ? "3=10 3=11" : "0=10 0=11");
    rc = type->apply (dds_dispose, wr, k, 0);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, type->has_key ? "3!" : "0!");
    rc = type->apply (dds_writedispose, wr, k, 12);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, type->has_key ? "3=12!" : "0=12!");
    rc = type->apply (dds_write, wr, k, 13);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, type->has_key ? "3=13" : "0=13");
    rc = type->apply (dds_unregister_instance, wr, k, 0);
    CU_ASSERT_EQ_FATAL (rc, 0);
    test_expect (rd, type, type->has_key ? "3?" : "0?");
  }
}

/* Without a router nothing gets from one wire domain to another, nor between partitions */
CU_Test (router_harness, isolation, .fini = test_fini, .timeout = 30)
{
  const struct test_type *type = &test_types[0];
  const dds_entity_t wr = test_create_writer (test_create_participant (1), type, "isolation", "p");
  const dds_entity_t rd_same = test_create_reader (test_create_participant (1), type, "isolation", "p");
  const dds_entity_t rd_other_partition = test_create_reader (test_create_participant (1), type, "isolation", "q");
  const dds_entity_t rd_other_domain = test_create_reader (test_create_participant (2), type, "isolation", "p");
  test_wait_matched (rd_same, 1);
  test_wait_matched (wr, 1);
  const dds_return_t rc = type->apply (dds_write, wr, 1, 1);
  CU_ASSERT_EQ_FATAL (rc, 0);
  test_expect (rd_same, type, "1=1");
  test_expect (rd_other_partition, type, "");
  test_expect (rd_other_domain, type, "");
}
