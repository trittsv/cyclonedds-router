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

/**
 * @brief Adds the types in the configuration
 *
 * To be called after loading the plugins, because the elements can refer to types of these.
 *
 * @param[in] registry  the registry
 * @param[in] n         number of elements
 * @param[in] elems     the "Idl" and "TypeMap" elements, must remain valid
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the reason is logged
 */
dds_return_t dds__router_registry_add_types (struct dds_router_registry *registry, uint32_t n, struct dds_router_params * const *elems);

/**
 * @brief Creates the descriptors for the types from IDL files, until then these can't be found
 *
 * It does nothing for those that already exist, the descriptors don't depend on the participant.
 *
 * @param[in] registry     the registry
 * @param[in] participant  any participant
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the reason is logged
 */
dds_return_t dds__router_registry_create_types (struct dds_router_registry *registry, dds_entity_t participant);

/**
 * @brief Finds a type provided by a plugin or an IDL file
 *
 * @param[in] registry    the registry
 * @param[in] topic_name  name of the topic, there can be a type specified for it
 * @param[in] type_name   name of the type, used if there is none for the topic
 *
 * @returns the descriptor, or NULL if there is none
 */
const dds_topic_descriptor_t *dds__router_registry_find_type (const struct dds_router_registry *registry, const char *topic_name, const char *type_name);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_REGISTRY_H */
