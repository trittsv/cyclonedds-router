// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_PROCESSOR_H
#define DDS__ROUTER_PROCESSOR_H

#include "dds/dds.h"

#include "dds__router_config.h"
#include "dds__router_registry.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* An instance of a processor from a plugin, with its inputs and outputs.

   There is an edge for each source domain of each input, with the processor as its sink. A lock
   ensures that only one of them, or the thread for the timer and for waking it up, calls the plugin at the same time. */

struct dds__router_processor_config {
  const struct dds_router_registry *registry;
  const struct dds__router_config *config;
  const struct dds__router_config_processor *processor;
  const dds_entity_t *participants; /* same indices as config->domains, NULL if it is only for validating the configuration */
  dds_duration_t type_timeout;      /* see dds__router_edge_config */
};

/**
 * @brief Creates a processor
 *
 * @param[out] processor  the processor
 * @param[in]  config     the configuration, what it refers to must remain valid
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the reason is logged
 */
dds_return_t dds__router_processor_new (struct dds_router_processor **processor, const struct dds__router_processor_config *config);

/** @brief Starts receiving data and the timer */
dds_return_t dds__router_processor_start (struct dds_router_processor *processor);

/** @brief Stops and frees the processor */
void dds__router_processor_free (struct dds_router_processor *processor);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_PROCESSOR_H */
