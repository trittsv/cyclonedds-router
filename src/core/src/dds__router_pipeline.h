// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_PIPELINE_H
#define DDS__ROUTER_PIPELINE_H

#include "dds/dds.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/router/plugin.h"

#include "dds__router_params.h"
#include "dds__router_registry.h"
#include "dds__router_type.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* The transforms of a route, instantiated for a single edge. All functions must be called by one
   thread at a time. */
struct dds__router_pipeline;

struct dds_router_endpoint {
  const struct dds__router_pipeline *pipeline;
  const char *source_topic;
  const char *type_name;
  const struct dds__router_type *type; /* NULL if unknown */
  char *topic; /* in the target domain, allocated */
  dds_qos_t *qos;
};

struct dds_router_sample {
  struct ddsi_serdata *serdata; /* has a reference */
  const char *source_topic;
  const char *type_name;
  const struct dds__router_type *type; /* NULL if unknown */
  const ddsi_typeinfo_t *type_info;    /* of the source writer, NULL if it has none */

  /* set by dds__router_pipeline_sample */
  const struct dds__router_pipeline *pipeline;
  const struct dds__router_type *data_type;
  void *data; /* deserialized using data_type, NULL if not needed so far */
};

/**
 * @brief Creates instances of the transforms
 *
 * @param[out] pipeline      the pipeline
 * @param[in]  registry      where to look up the components
 * @param[in]  n_components  number of components
 * @param[in]  components    their elements in the configuration, must remain valid
 * @param[in]  source        source domain, the name must remain valid
 * @param[in]  target        target domain, the name must remain valid
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the reason is logged
 */
dds_return_t dds__router_pipeline_new (struct dds__router_pipeline **pipeline, const struct dds_router_registry *registry, uint32_t n_components, struct dds_router_params * const *components, const struct dds__router_domain_info *source, const struct dds__router_domain_info *target);

/** @brief Frees the pipeline, may be NULL */
void dds__router_pipeline_free (struct dds__router_pipeline *pipeline);

/** @brief Returns whether any of the transforms requires the type to be known, the pipeline may be NULL */
bool dds__router_pipeline_needs_type (const struct dds__router_pipeline *pipeline);

/** @brief Applies the transforms to a new writer */
dds_router_verdict_t dds__router_pipeline_endpoint (const struct dds__router_pipeline *pipeline, struct dds_router_endpoint *endpoint);

/** @brief Applies the transforms to a sample, this can replace its serdata */
dds_router_verdict_t dds__router_pipeline_sample (const struct dds__router_pipeline *pipeline, struct dds_router_sample *sample);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_PIPELINE_H */
