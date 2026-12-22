// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_CONFIG_H
#define DDS__ROUTER_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"

#include "dds__router_params.h"
#include "dds__router_reader_cache.h"

#if defined (__cplusplus)
extern "C" {
#endif

struct dds__router_config_domain {
  char *name;
  dds_domainid_t id;
  char *cyclonedds; /* configuration for Cyclone as accepted by dds_create_domain, "" for the defaults */
};

struct dds__router_strings {
  uint32_t n;
  char **strs;
};

/* Elements that are up to plugins */
struct dds__router_components {
  uint32_t n;
  struct dds_router_params **elems;
};

struct dds__router_indices {
  uint32_t n;
  uint32_t *idx;
};

/* Forwards from each of the domains in "from" to each of those in "to", except to itself. For a
   mesh the two are the same. */
struct dds__router_config_route {
  char *name;
  bool mesh;
  struct dds__router_indices from; /* indices of the domains */
  struct dds__router_indices to;
  struct dds__router_strings include; /* patterns for topic names, empty for all */
  struct dds__router_strings exclude;
  uint32_t queue; /* maximum number of samples, for each topic */
  enum dds__router_overflow overflow;
  struct dds__router_components components; /* in the order of processing */
};

/* The strings of these are owned by the element */
struct dds__router_config_input {
  const char *name;  /* "" if there is none */
  const char *topic; /* pattern */
  struct dds__router_indices domains;
  uint32_t queue;
  enum dds__router_overflow overflow;
};

struct dds__router_config_output {
  const char *name;  /* "" if there is none */
  const char *topic; /* NULL if it is the same as that of the input */
  uint32_t domain;   /* index */
  const struct dds_router_params *elem; /* contains the transforms */
};

struct dds__router_config_processor {
  const char *name;
  const struct dds_router_params *elem;
  uint32_t n_inputs;
  struct dds__router_config_input *inputs;
  uint32_t n_outputs;
  struct dds__router_config_output *outputs;
};

struct dds__router_config {
  struct dds__router_components plugins;
  struct dds__router_components types; /* "Idl" and "TypeMap" */
  struct dds__router_components processor_elems;
  uint32_t n_domains;
  struct dds__router_config_domain *domains;
  uint32_t n_routes;
  struct dds__router_config_route *routes;
  uint32_t n_processors;
  struct dds__router_config_processor *processors; /* same indices as processor_elems */
};

/**
 * @brief Reads and validates the configuration
 *
 * Errors are logged with the location in the configuration.
 *
 * @param[out] config     the configuration, to be freed with dds__router_config_fini
 * @param[in]  n_sources  number of sources
 * @param[in]  sources    names of files (optionally preceded by "file://") or XML starting with a '<',
 *                        together these form the configuration
 *
 * @returns DDS_RETCODE_OK, or DDS_RETCODE_BAD_PARAMETER if it is invalid (then there is nothing to free)
 */
dds_return_t dds__router_config_init (struct dds__router_config *config, uint32_t n_sources, const char * const *sources);

/** @brief Frees the contents of the configuration */
void dds__router_config_fini (struct dds__router_config *config);

/** @brief Returns whether a route is for the topic */
bool dds__router_config_route_accepts (const struct dds__router_config_route *route, const char *topic_name);

/** @brief Returns whether the name matches a pattern: '*' is any sequence of characters, '?' any single one */
bool dds__router_match_pattern (const char *pattern, const char *str);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_CONFIG_H */
