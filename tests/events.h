// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef EVENTS_H
#define EVENTS_H

#include "dds__router_reader_cache.h"
#include "test_common.h"

/* Reader that records all operations, for checking what is not visible using an ordinary reader */
struct cache_reader {
  dds_entity_t rd;
  struct dds_rhc *rhc;
};

#define MAX_EVENTS 32

/** @brief Creates topic + reader with the QoS of test_create_qos, in the default partition */
struct cache_reader create_cache_reader (dds_entity_t pp, const char *topic_name, const struct test_type *type, bool use_desc, bool request_keyhash, uint32_t max_samples, enum dds__router_overflow overflow);

/** @brief Gets key and value. Any endpoint for the type can be used for getting a sertype that can interpret the data. */
void decode (dds_entity_t typed_endpoint, const struct test_type *type, const struct ddsi_serdata *sd, uint32_t *key, int32_t *value);

/** @brief Waits for n events and that nothing follows, returns the actual number */
uint32_t take_n (struct dds_rhc *rhc, struct dds__router_event events[MAX_EVENTS], uint32_t n);

/** @brief Waits until n samples have been received since the start, without taking any */
void wait_received (struct dds_rhc *rhc, uint32_t n);

/**
 * @brief Checks and frees the events
 *
 * The format is that of test_expect, except that it gives the operations instead of the state: "!"
 * for a dispose, "?" for an unregister and also "-" for losing the writer or "-!" if that disposes
 * the instances.
 */
void check_events (struct dds__router_event *events, uint32_t n, dds_entity_t typed_endpoint, const struct test_type *type, const char *expected);

/** @brief Combination of take_n and check_events */
void expect_events (const struct cache_reader *cr, dds_entity_t typed_endpoint, const struct test_type *type, uint32_t n, const char *expected);

/**
 * @brief Waits until the reader has matched a total number of writers, of which some remain
 *
 * In contrast with the list of matched publications the status is updated after the reader's
 * history cache has been informed.
 */
void wait_writer_lost (dds_entity_t rd, uint32_t total, uint32_t current);

#endif /* EVENTS_H */
