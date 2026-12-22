// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_BRIDGE_H
#define DDS__ROUTER_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"

#include "dds__router_reader_cache.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* Forwards a topic from one domain to another.

   Each writer in the source domain is represented by a writer of its own in the target domain, its
   mirror. This has the same QoS and exists for as long as the source writer does, hence everything
   that depends on the writer (ownership, liveliness, registrations of instances, partitions) works
   in the target domain without the router having to know about it.

   A bridge has a single source and a single target, forwarding from or to multiple domains requires
   multiple bridges. Each has its own reader, buffer and thread, so that one that is slow doesn't
   affect the others. Cyclone shares the samples between the readers.

   All bridges in a domain must use the same participant: the reader ignores all writers of its own
   participant, which prevents data from going round in circles. It follows that data forwarded into a
   domain isn't forwarded from there to yet another one. */
struct dds__router_bridge;

struct dds__router_bridge_config {
  dds_entity_t source; /* participant */
  dds_entity_t target; /* participant */
  const char *topic_name;
  const char *type_name;
  bool has_key;
  const dds_topic_descriptor_t *desc; /* NULL if unknown */
  bool no_keyhash; /* don't ask for the key hash, for testing what happens if a source doesn't provide it */
  const dds_qos_t *reader_qos; /* determines which writers match, NULL for the default */
  uint32_t max_samples; /* size of the reader cache */
  enum dds__router_overflow overflow;
};

struct dds__router_bridge_stats {
  struct dds__router_reader_cache_stats input;
  uint32_t mirrors;      /* current number of mirrors */
  uint64_t forwarded;    /* number of samples written */
  /* Samples not forwarded: */
  uint64_t no_mirror;    /* creating the mirror failed */
  uint64_t no_identity;  /* instance unknown, but the QoS of the writer requires it */
  uint64_t no_payload;   /* only a key hash that can't be converted to a key */
  uint64_t write_failed; /* writing failed, e.g. a timeout */
};

/**
 * @brief Creates a bridge
 *
 * It starts receiving data immediately, but it doesn't forward anything until it is started.
 *
 * @param[out] bridge  the new bridge
 * @param[in]  config  the configuration, not needed afterwards
 *
 * @returns DDS_RETCODE_OK or an error code
 */
dds_return_t dds__router_bridge_new (struct dds__router_bridge **bridge, const struct dds__router_bridge_config *config);

/** @brief Starts forwarding data */
dds_return_t dds__router_bridge_start (struct dds__router_bridge *bridge);

/** @brief Stops forwarding data, but retains the mirrors and continues receiving. It can be started again. */
void dds__router_bridge_stop (struct dds__router_bridge *bridge);

/** @brief Stops the bridge if needed, then frees it */
void dds__router_bridge_free (struct dds__router_bridge *bridge);

/** @brief Gets the statistics */
void dds__router_bridge_get_stats (struct dds__router_bridge *bridge, struct dds__router_bridge_stats *stats);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_BRIDGE_H */
