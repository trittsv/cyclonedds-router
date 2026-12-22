// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef TEST_COMMON_H
#define TEST_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "CUnit/Test.h"
#include "dds/dds.h"

/* Everything in a test runs in a single process. Cyclone delivers data directly between
   participants in the same domain, so to have the applications and the router communicate the way
   they do in a real system, each participant gets a Cyclone domain of its own. Those that have
   the same "wire domain" (Cyclone: ExternalDomainId) discover each other and communicate using
   RTPS over the loopback interface.

   A domain tag containing the process id isolates tests running in parallel. */

#define TEST_TIMEOUT DDS_SECS (5)

/* Time in which nothing should happen for concluding that nothing will happen */
#define TEST_SETTLE_TIME DDS_MSECS (200)

/** @brief Returns the Cyclone configuration for a domain, to be freed with ddsrt_free */
char *test_domain_config (uint32_t wire_domain);

/** @brief Creates a participant in a new Cyclone domain that uses the given wire domain */
dds_entity_t test_create_participant (uint32_t wire_domain);

/** @brief Deletes all entities and domains */
void test_fini (void);

typedef bool (*test_condition_t) (void *arg);

/** @brief Polls until the condition is true, returns false if that takes longer than the timeout */
bool test_wait_until (test_condition_t condition, void *arg, dds_duration_t timeout);

/** @brief Waits until a writer or reader has exactly n matching endpoints, fails the test if it doesn't happen */
void test_wait_matched (dds_entity_t endpoint, uint32_t n);

/**
 * @brief Waits until the reader has matched a total number of writers, of which some remain
 *
 * In contrast with the list of matched publications the status is updated after the reader's
 * history cache has been informed.
 */
void test_wait_writer_lost (dds_entity_t rd, uint32_t total, uint32_t current);

/* The test types all have a value and optionally a key. Tests use small numbers for the keys, how
   that maps to the key fields depends on the type. For a keyless type the key is ignored on
   writing and 0 on reading. */
struct test_type {
  const char *name;
  const dds_topic_descriptor_t *desc;
  bool has_key;
  bool has_type_info;
  /* operation is one of dds_write, dds_writedispose, dds_dispose, dds_unregister_instance */
  dds_return_t (*apply) (dds_return_t (*operation) (dds_entity_t wr, const void *data), dds_entity_t wr, uint32_t key, int32_t value);
  void (*get) (const void *sample, uint32_t *key, int32_t *value);
};

extern const struct test_type test_types[];
extern const size_t test_types_count;

/** @brief Returns reliable, keep-all, transient-local QoS without automatic dispose on unregister */
dds_qos_t *test_create_qos (void);

/** @brief Creates topic + writer with the QoS of test_create_qos in the given partition (NULL for the default one) */
dds_entity_t test_create_writer (dds_entity_t pp, const struct test_type *type, const char *topic_name, const char *partition);

/** @brief Creates topic + reader with the QoS of test_create_qos in the given partition (NULL for the default one) */
dds_entity_t test_create_reader (dds_entity_t pp, const struct test_type *type, const char *topic_name, const char *partition);

/**
 * @brief Takes samples from the reader and checks they are what is expected, and that nothing follows
 *
 * The expected samples are a space-separated list, empty for checking that there is no data:
 *
 *   k=v   sample with key k and value v
 *   k     no data, only a state change (always followed by one of the below)
 *   ...!  the instance is disposed
 *   ...?  the instance has no writers
 *
 * E.g. "1=10 1=11 1!". The reader is an ordinary one, therefore:
 *
 * - the instance state is the one at the time of reading, check the data before changing the state
 * - the order is only defined within an instance, so only that is checked
 *
 * @param[in] rd        the reader
 * @param[in] type      type of the reader
 * @param[in] expected  the expected samples
 */
void test_expect (dds_entity_t rd, const struct test_type *type, const char *expected);

#endif /* TEST_COMMON_H */
