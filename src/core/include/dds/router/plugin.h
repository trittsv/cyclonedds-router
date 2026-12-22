// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS_ROUTER_PLUGIN_H
#define DDS_ROUTER_PLUGIN_H

/** @file plugin.h
 *
 * Interface for plugins, shared libraries that the router loads because of an element
 *
 *     <Plugins><Plugin type="fleet"/></Plugins>
 *
 * in its configuration. By default the library is named "router_fleet" (with the usual prefix and
 * suffix of the platform) and has an entry point "fleet_create_router_plugin". That registers the
 * components, which can then be used as elements in a route.
 *
 * A transform processes the data on its way from the source to the target domain. There is an
 * instance of it for each pair of source and target domain of the route. All functions of an
 * instance are called by a single thread, but different instances can be used at the same time.
 *
 * The interface may still change, DDS_ROUTER_ABI_VERSION is 0 until it is stable.
 */

#include <stddef.h>
#include <stdint.h>

#include "dds/dds.h"
#include "dds/router/export.h"

#if defined (__cplusplus)
extern "C" {
#endif

#define DDS_ROUTER_ABI_VERSION 0

/** An element in the configuration */
typedef struct dds_router_params dds_router_params_t;

/** Where a plugin registers its components */
typedef struct dds_router_registry dds_router_registry_t;

/** A writer in the target domain that is about to be created. It represents a writer in the source domain. */
typedef struct dds_router_endpoint dds_router_endpoint_t;

/** A sample on its way from the source to the target domain */
typedef struct dds_router_sample dds_router_sample_t;

typedef enum dds_router_verdict {
  DDS_ROUTER_PASS, /**< continue with the next component */
  DDS_ROUTER_DROP  /**< don't forward it */
} dds_router_verdict_t;

/** The transform changes something. That is not allowed in a mesh, where data goes both ways. */
#define DDS_ROUTER_MODIFIES (1u << 0)

/** The transform needs dds_router_endpoint_type and dds_router_sample_type to be available. Topics
    are not forwarded until their type is known. This isn't needed for accessing the data using a
    descriptor that is part of the plugin. */
#define DDS_ROUTER_NEEDS_TYPE (1u << 1)

typedef struct dds_router_transform_ops {
  /** Combination of the flags above */
  uint32_t flags;

  /** Creates an instance. The parameters remain valid until it is destroyed. For validating the
      configuration instances are also created that are never used. NULL if there is no state. */
  dds_return_t (*create) (const dds_router_params_t *params, void **state);

  /** Destroys an instance, may be NULL */
  void (*destroy) (void *state);

  /** Called before creating a writer in the target domain, may be NULL. This can also happen again
      for the same source writer, e.g. if it lost its liveliness for some time. */
  dds_router_verdict_t (*on_endpoint) (void *state, dds_router_endpoint_t *endpoint);

  /** Called for each sample, may be NULL */
  dds_router_verdict_t (*on_sample) (void *state, dds_router_sample_t *sample);
} dds_router_transform_ops_t;

/**
 * @brief Entry point of a plugin
 *
 * @param[in] registry     for registering components
 * @param[in] abi_version  DDS_ROUTER_ABI_VERSION of the router
 * @param[in] params       the "Plugin" element, only valid during the call
 *
 * @returns DDS_RETCODE_OK, or an error code for refusing to be loaded
 */
typedef dds_return_t (*dds_router_create_plugin_fn_t) (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params);

#if defined (_WIN32)
#define DDS_ROUTER_PLUGIN_EXPORT __declspec (dllexport)
#else
#define DDS_ROUTER_PLUGIN_EXPORT __attribute__ ((visibility ("default")))
#endif

#if defined (__cplusplus)
#define DDS_ROUTER_PLUGIN_EXTERN extern "C"
#else
#define DDS_ROUTER_PLUGIN_EXTERN extern
#endif

/** Declares the entry point of a plugin, to be put before its definition */
#define DDS_ROUTER_DECLARE_PLUGIN(type) \
  DDS_ROUTER_PLUGIN_EXTERN DDS_ROUTER_PLUGIN_EXPORT dds_return_t type##_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)

/**
 * @brief Registers a transform
 *
 * @param[in] registry  the registry
 * @param[in] name      name of the element in the configuration, must be unique
 * @param[in] ops       the operations, copied
 * @param[in] ops_size  sizeof (*ops)
 *
 * @returns DDS_RETCODE_OK, or an error code if the name is already in use or the operations are
 *          not supported by this version of the router
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_register_transform (dds_router_registry_t *registry, const char *name, const dds_router_transform_ops_t *ops, size_t ops_size);

/**
 * @brief Registers a type
 *
 * It is used for writers that have a type with this name but don't provide type information. For all
 * others the router gets the type from the participants in the source domain.
 *
 * @param[in] registry  the registry
 * @param[in] desc      descriptor generated by idlc, must remain valid while the plugin is loaded
 *
 * @returns DDS_RETCODE_OK, or an error code if the name is already in use or the descriptor is invalid
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_register_type (dds_router_registry_t *registry, const dds_topic_descriptor_t *desc);

/** @name Parameters
 *
 * Environment variables ("${NAME}") are already expanded. Variables depending on the route remain,
 * see dds_router_endpoint_expand. These are "${source.name}", "${source.id}", "${target.name}"
 * and "${target.id}".
 *
 * @{ */

/** @brief Returns the name of the element */
DDS_ROUTER_EXPORT const char *dds_router_params_name (const dds_router_params_t *params);

/** @brief Returns the value of an attribute, or NULL if there is none */
DDS_ROUTER_EXPORT const char *dds_router_params_attr (const dds_router_params_t *params, const char *name);

/** @brief Returns the text in the element, "" if there is none */
DDS_ROUTER_EXPORT const char *dds_router_params_text (const dds_router_params_t *params);

/** @brief Returns a child element, or NULL if there are no more */
DDS_ROUTER_EXPORT const dds_router_params_t *dds_router_params_child (const dds_router_params_t *params, uint32_t index);

/**
 * @brief Checks that there are only known attributes and elements, and logs an error if not
 *
 * @param[in] params    the element
 * @param[in] attrs     known attributes, separated by spaces
 * @param[in] children  known child elements, separated by spaces
 *
 * @returns DDS_RETCODE_OK or DDS_RETCODE_BAD_PARAMETER
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_params_check (const dds_router_params_t *params, const char *attrs, const char *children);

/**
 * @brief Logs an error including the location of the element in the configuration
 *
 * @returns DDS_RETCODE_BAD_PARAMETER
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_params_error (const dds_router_params_t *params, const char *message);

/** @}
 *  @name Endpoints
 *  @{ */

/** @brief Returns the name of the topic in the source domain */
DDS_ROUTER_EXPORT const char *dds_router_endpoint_source_topic (const dds_router_endpoint_t *endpoint);

/** @brief Returns the name of the type */
DDS_ROUTER_EXPORT const char *dds_router_endpoint_type_name (const dds_router_endpoint_t *endpoint);

/** @brief Returns the type, valid during the call. NULL if it is unknown, see DDS_ROUTER_NEEDS_TYPE. */
DDS_ROUTER_EXPORT const dds_topic_descriptor_t *dds_router_endpoint_type (const dds_router_endpoint_t *endpoint);

/** @brief Returns the name of the topic in the target domain */
DDS_ROUTER_EXPORT const char *dds_router_endpoint_topic (const dds_router_endpoint_t *endpoint);

/** @brief Sets the name of the topic in the target domain */
DDS_ROUTER_EXPORT dds_return_t dds_router_endpoint_set_topic (dds_router_endpoint_t *endpoint, const char *name);

/**
 * @brief Returns the QoS of the writer in the target domain
 *
 * It initially is that of the source writer and can be changed, including the partitions.
 */
DDS_ROUTER_EXPORT dds_qos_t *dds_router_endpoint_qos (dds_router_endpoint_t *endpoint);

/** @brief Returns the string with all variables expanded, to be freed with dds_free */
DDS_ROUTER_EXPORT char *dds_router_endpoint_expand (const dds_router_endpoint_t *endpoint, const char *str);

/** @}
 *  @name Samples
 *  @{ */

#define DDS_ROUTER_STATUS_DATA       (1u << 0) /**< there is data, not only the key */
#define DDS_ROUTER_STATUS_DISPOSE    (1u << 1) /**< disposes the instance */
#define DDS_ROUTER_STATUS_UNREGISTER (1u << 2) /**< unregisters the instance */

/** @brief Returns what the sample does, a combination of the DDS_ROUTER_STATUS values */
DDS_ROUTER_EXPORT uint32_t dds_router_sample_status (const dds_router_sample_t *sample);

/** @brief Returns the source timestamp */
DDS_ROUTER_EXPORT dds_time_t dds_router_sample_source_timestamp (const dds_router_sample_t *sample);

/** @brief Returns the name of the topic in the source domain */
DDS_ROUTER_EXPORT const char *dds_router_sample_source_topic (const dds_router_sample_t *sample);

/** @brief Returns the name of the type */
DDS_ROUTER_EXPORT const char *dds_router_sample_type_name (const dds_router_sample_t *sample);

/** @brief Returns the type, valid during the call. NULL if it is unknown, see DDS_ROUTER_NEEDS_TYPE. */
DDS_ROUTER_EXPORT const dds_topic_descriptor_t *dds_router_sample_type (const dds_router_sample_t *sample);

/**
 * @brief Gets the data as a C struct
 *
 * This fails if the descriptor isn't for the type of the source writer. If the writer provides type
 * information then the types have to be the same, else only the name of the type is compared.
 *
 * @param[in]  sample  the sample
 * @param[in]  desc    descriptor generated by idlc that is part of the plugin, or the one returned by
 *                     dds_router_sample_type
 * @param[out] data    the data, valid until it is changed or on_sample returns. Only the key fields are
 *                     set if DDS_ROUTER_STATUS_DATA is not set.
 *
 * @returns DDS_RETCODE_OK, DDS_RETCODE_NO_DATA if only a hash of the key is known,
 *          DDS_RETCODE_PRECONDITION_NOT_MET if the type is a different one, or
 *          DDS_RETCODE_BAD_PARAMETER if the data or the descriptor is invalid
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_sample_get (dds_router_sample_t *sample, const dds_topic_descriptor_t *desc, const void **data);

/**
 * @brief Changes the data
 *
 * For changing only some of the fields, copy the struct returned by dds_router_sample_get and set
 * these in the copy. It may share strings, sequences etc. with the original.
 *
 * @param[in] sample  the sample, DDS_ROUTER_STATUS_DATA must be set
 * @param[in] desc    same as for dds_router_sample_get
 * @param[in] data    the new data, copied. The key fields must have the same value as before.
 *
 * @returns DDS_RETCODE_OK, DDS_RETCODE_NO_DATA if there is only a key,
 *          DDS_RETCODE_PRECONDITION_NOT_MET if the type or the key is a different one, or
 *          DDS_RETCODE_BAD_PARAMETER if the data or the descriptor is invalid
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_sample_set (dds_router_sample_t *sample, const dds_topic_descriptor_t *desc, const void *data);

/**
 * @brief Gets the serialized data
 *
 * This is what is sent over the network: a header of 4 bytes that specifies the encoding and
 * endianness, followed by the data, or only the key if DDS_ROUTER_STATUS_DATA is not set.
 *
 * @param[in]  sample  the sample
 * @param[out] data    the data, valid until it is changed or on_sample returns
 * @param[out] size    size of the data including the header
 *
 * @returns DDS_RETCODE_OK, or DDS_RETCODE_NO_DATA if only a hash of the key is known
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_sample_get_cdr (const dds_router_sample_t *sample, const void **data, size_t *size);

/**
 * @brief Changes the serialized data
 *
 * It must be valid for the type of the topic and must not change the key.
 *
 * @param[in] sample  the sample
 * @param[in] data    the new data including the header, copied
 * @param[in] size    size of the data including the header
 *
 * @returns DDS_RETCODE_OK, or DDS_RETCODE_BAD_PARAMETER if the size is invalid
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_sample_set_cdr (dds_router_sample_t *sample, const void *data, size_t size);

/** @} */

#if defined (__cplusplus)
}
#endif

#endif /* DDS_ROUTER_PLUGIN_H */
