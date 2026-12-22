// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_EDGE_H
#define DDS__ROUTER_EDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"

#include "dds__router_bridge.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* Forwards topics from one domain to another. The topics are discovered automatically: there is a
   bridge for each group of writers that exists in the source domain.

   An edge has a single source and a single target, forwarding from or to multiple domains requires
   multiple edges. Each has its own thread, so that one that is slow doesn't affect the others.
   Cyclone shares the samples between the readers.

   All edges must use the same participant for a domain: the readers ignore all writers of their own
   participant, which prevents data from going round in circles. It follows that data forwarded into a
   domain isn't forwarded from there to yet another one. */
struct dds__router_edge;

struct dds__router_edge_config {
  const char *name;    /* for messages, must remain valid */
  dds_entity_t source; /* participant */
  dds_entity_t target; /* participant, unused if there is a sink */
  struct dds__router_domain_info source_domain; /* the name must remain valid */
  /* Returns whether to forward a topic, called by the thread of the edge */
  bool (*accept_topic) (void *arg, const char *topic_name);
  void *accept_topic_arg;
  const struct dds__router_pipeline *pipeline; /* transforms, NULL if none. Must not be used by another edge. */
  const struct dds__router_sink *sink; /* gets the data instead of the target, NULL if none. Must remain valid. */
  bool needs_type; /* whether the sink needs to know the type */
  const struct dds_router_registry *registry;  /* for types from plugins and IDL files, NULL if none */
  dds_duration_t type_timeout; /* after which data is forwarded without knowing the type, unless a transform needs it. 0 for not requesting it. */
  bool no_keyhash;      /* see dds__router_bridge_config */
  uint32_t max_samples; /* for each bridge */
  enum dds__router_overflow overflow;
};

struct dds__router_edge_stats {
  uint32_t bridges; /* current number of bridges */
  uint32_t waiting; /* current number of writer groups that aren't forwarded because the type is unknown */
  struct dds__router_bridge_stats total; /* for all bridges, including those that no longer exist */
};

/**
 * @brief Creates an edge
 *
 * @param[out] edge    the new edge
 * @param[in]  config  the configuration, not needed afterwards
 *
 * @returns DDS_RETCODE_OK or an error code
 */
dds_return_t dds__router_edge_new (struct dds__router_edge **edge, const struct dds__router_edge_config *config);

/** @brief Starts discovering topics and forwarding data */
dds_return_t dds__router_edge_start (struct dds__router_edge *edge);

/** @brief Stops the thread. Existing bridges are retained and continue receiving, it can be started again. */
void dds__router_edge_stop (struct dds__router_edge *edge);

/** @brief Stops the edge if needed, then frees it */
void dds__router_edge_free (struct dds__router_edge *edge);

/** @brief Gets the statistics */
void dds__router_edge_get_stats (struct dds__router_edge *edge, struct dds__router_edge_stats *stats);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_EDGE_H */
