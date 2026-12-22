// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_SAMPLE_H
#define DDS__ROUTER_SAMPLE_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/atomics.h"
#include "dds/router/plugin.h"

#include "dds__router_params.h"
#include "dds__router_type.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* A writer in the source domain. It is reference counted because a plugin can retain samples for longer
   than the writer exists. */
struct dds__router_source {
  ddsrt_atomic_uint32_t refc;
  dds_instance_handle_t writer;
  struct dds__router_domain_info domain;
  char *topic_name;
  char *type_name;
  bool has_key;
  struct dds__router_type *type; /* NULL if unknown */
  ddsi_typeinfo_t *type_info;    /* NULL if the writer doesn't provide it */
  dds_qos_t *qos;
  bool lost; /* only for processors, protected by the lock of the processor */
};

/** @brief Creates a source from the endpoint of the writer, all other arguments are optional */
struct dds__router_source *dds__router_source_new (const dds_builtintopic_endpoint_t *ep, dds_instance_handle_t writer, bool has_key, struct dds__router_type *type, const struct dds__router_domain_info *domain);

/** @brief Drops a reference, the source may be NULL */
void dds__router_source_unref (struct dds__router_source *source);

/* Types for descriptors that are part of a plugin, created when these are first used */
struct dds__router_types {
  uint32_t n;
  struct dds__router_type **types;
};

/** @brief Frees the types, there must not be any samples left that use them */
void dds__router_types_fini (struct dds__router_types *types);

struct dds_router_sample {
  struct ddsi_serdata *serdata;      /* has a reference */
  struct dds__router_source *source; /* has a reference only if the sample is a copy */
  struct dds__router_types *types;   /* for accessing the data */
  const struct dds__router_type *data_type;
  void *data; /* deserialized using data_type, NULL if not needed so far */
};

/** @brief Frees the deserialized data */
void dds__router_sample_free_data (struct dds_router_sample *sample);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_SAMPLE_H */
