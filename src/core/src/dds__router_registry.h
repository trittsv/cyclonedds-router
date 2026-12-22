// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_REGISTRY_H
#define DDS__ROUTER_REGISTRY_H

#include "dds/router/plugin.h"

#include "dds__router_params.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* The loaded plugins and their components */

/** @brief Creates a registry without any plugins */
struct dds_router_registry *dds__router_registry_new (void);

/** @brief Unloads the plugins, there must not be any instances of their components left */
void dds__router_registry_free (struct dds_router_registry *registry);

/**
 * @brief Loads a plugin
 *
 * @param[in] registry  the registry
 * @param[in] params    the "Plugin" element
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the reason is logged
 */
dds_return_t dds__router_registry_load (struct dds_router_registry *registry, const struct dds_router_params *params);

/** @brief Returns the operations of a transform, or NULL if there is none with this name */
const struct dds_router_transform_ops *dds__router_registry_find (const struct dds_router_registry *registry, const char *name);

/** @brief Returns the operations of a processor, or NULL if there is none with this name */
const struct dds_router_processor_ops *dds__router_registry_find_processor (const struct dds_router_registry *registry, const char *name);

/** @brief Returns the descriptor of a type registered by a plugin, or NULL if there is none with this name */
const dds_topic_descriptor_t *dds__router_registry_find_type (const struct dds_router_registry *registry, const char *type_name);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_REGISTRY_H */
