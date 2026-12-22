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
 * components, which can then be used as elements in a route or in "Processors".
 *
 * A transform processes the data on its way from the source to the target domain. There is an
 * instance of it for each pair of source and target domain of the route. All functions of an
 * instance are called by a single thread, but different instances can be used at the same time.
 *
 * A processor has any number of inputs and outputs, in any of the domains, and can also do something
 * periodically. It is for what isn't possible with routes: combining data, creating new data, or
 * changing when it is sent. There is a single instance of it. Its functions are never called at the same
 * time, but not always by the same thread.
 *
 * The functions of the router for processors, outputs, endpoints and samples must only be called from
 * within the functions of the component. The only exception is dds_router_processor_wake.
 *
 * Processors can also connect the router to something other than DDS. While one of its functions is
 * waiting, e.g. for a network, the processor doesn't receive any data. It should therefore do that in a
 * thread of its own: on_sample passes the data to that thread, and if the thread has data to write it
 * calls dds_router_processor_wake for on_wake to do so.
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

/** A sample received from a source domain */
typedef struct dds_router_sample dds_router_sample_t;

/** An instance of a processor */
typedef struct dds_router_processor dds_router_processor_t;

/** An "Input" element of a processor */
typedef struct dds_router_input dds_router_input_t;

/** An "Output" element of a processor */
typedef struct dds_router_output dds_router_output_t;

typedef enum dds_router_verdict {
  DDS_ROUTER_PASS, /**< continue with the next component */
  DDS_ROUTER_DROP  /**< don't forward it */
} dds_router_verdict_t;

/** The transform changes something. That is not allowed in a mesh, where data goes both ways. */
#define DDS_ROUTER_MODIFIES (1u << 0)

/** The component needs dds_router_endpoint_type and dds_router_sample_type to be available. Topics
    are not received until their type is known. This isn't needed for accessing the data using a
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

typedef struct dds_router_processor_ops {
  /** Either 0 or DDS_ROUTER_NEEDS_TYPE */
  uint32_t flags;

  /** Creates the instance. The parameters remain valid until it is destroyed. They have an attribute
      "name" and elements "Input" and "Output", which the router checks. For validating the
      configuration an instance is also created that is never used. NULL if there is no state. */
  dds_return_t (*create) (const dds_router_params_t *params, dds_router_processor_t *processor, void **state);

  /** Destroys the instance, may be NULL */
  void (*destroy) (void *state);

  /** Called for each sample, may be NULL */
  void (*on_sample) (void *state, const dds_router_input_t *input, dds_router_sample_t *sample);

  /** Called if a source writer is deleted or loses its liveliness, after all of its samples. This is the
      last opportunity for forwarding any of them. Also called when stopping the router. May be NULL. */
  void (*on_source_lost) (void *state, const dds_router_input_t *input, dds_instance_handle_t writer);

  /** Called periodically if dds_router_processor_set_timer was called, may be NULL */
  void (*on_timer) (void *state);

  /** Called once before any of the above except for create, but not if the instance is only for validating
      the configuration. This is where to create threads, open connections etc. An error prevents the
      router from starting. "destroy" is called in any case. May be NULL. */
  dds_return_t (*start) (void *state);

  /** Called after dds_router_processor_wake, may be NULL */
  void (*on_wake) (void *state);
} dds_router_processor_ops_t;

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

/** @brief Registers a processor, same as dds_router_register_transform */
DDS_ROUTER_EXPORT dds_return_t dds_router_register_processor (dds_router_registry_t *registry, const char *name, const dds_router_processor_ops_t *ops, size_t ops_size);

/**
 * @brief Registers a type
 *
 * It is used for writers that have a type with this name, or for which the configuration specifies it,
 * but that don't provide type information. For all others the router gets the type from the
 * participants in the source domain.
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
 * @brief Gets an attribute that is a duration
 *
 * It must be a number followed by a unit (ns, us, ms, s, min, hr, day) or "inf". If not an error is
 * logged.
 *
 * @param[in]     params  the element
 * @param[in]     name    name of the attribute
 * @param[in,out] value   the duration, remains unchanged if there is no such attribute
 *
 * @returns DDS_RETCODE_OK or DDS_RETCODE_BAD_PARAMETER
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_params_duration (const dds_router_params_t *params, const char *name, dds_duration_t *value);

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

/** @brief Returns the name of the source domain in the configuration */
DDS_ROUTER_EXPORT const char *dds_router_sample_source_domain (const dds_router_sample_t *sample);

/** @brief Returns the handle of the source writer, unique in the router */
DDS_ROUTER_EXPORT dds_instance_handle_t dds_router_sample_source_writer (const dds_router_sample_t *sample);

/** Identifies an instance within a topic. If the topic has no key it is always 0. */
typedef struct dds_router_instance {
  unsigned char value[16];
} dds_router_instance_t;

/** @brief Gets the instance, returns DDS_RETCODE_NO_DATA if it is unknown (neither a key hash nor type information) */
DDS_ROUTER_EXPORT dds_return_t dds_router_sample_instance (const dds_router_sample_t *sample, dds_router_instance_t *instance);

/**
 * @brief Copies a sample for using it later on
 *
 * The serialized data is shared, not copied. All copies must be freed with dds_router_sample_free, at
 * the latest when the instance of the component is destroyed.
 */
DDS_ROUTER_EXPORT dds_router_sample_t *dds_router_sample_copy (const dds_router_sample_t *sample);

/** @brief Frees a copy of a sample, may be NULL */
DDS_ROUTER_EXPORT void dds_router_sample_free (dds_router_sample_t *sample);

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

/** @}
 *  @name Processors
 *  @{ */

/** @brief Returns the name of an input, "" if it has none. Several inputs can have the same name. */
DDS_ROUTER_EXPORT const char *dds_router_input_name (const dds_router_input_t *input);

/** @brief Returns an output, or NULL if there are no more */
DDS_ROUTER_EXPORT dds_router_output_t *dds_router_processor_output (dds_router_processor_t *processor, uint32_t index);

/** @brief Returns the output with this name, or NULL if there is none */
DDS_ROUTER_EXPORT dds_router_output_t *dds_router_processor_find_output (dds_router_processor_t *processor, const char *name);

/** @brief Sets how often on_timer is called, DDS_INFINITY for never. The first time is after one period. */
DDS_ROUTER_EXPORT dds_return_t dds_router_processor_set_timer (dds_router_processor_t *processor, dds_duration_t period);

/**
 * @brief Has the router call on_wake as soon as possible
 *
 * This can be called by any thread, from "create" until "destroy" returns. It never waits for a function
 * of the component, so it is allowed to hold a lock that these need as well. If it is called several times
 * before on_wake is called, then that may only happen once.
 */
DDS_ROUTER_EXPORT void dds_router_processor_wake (dds_router_processor_t *processor);

/**
 * @brief Forwards a sample, or a copy of one
 *
 * This is the same as what a route does: each source writer is represented by a writer of its own that
 * exists for as long as the source writer does. It has the same QoS, except for what the "Output"
 * element specifies.
 *
 * @returns DDS_RETCODE_OK, DDS_RETCODE_ALREADY_DELETED if the source writer is lost,
 *          DDS_RETCODE_NO_DATA if only a hash of the key is known, or another error
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_output_forward (dds_router_output_t *output, const dds_router_sample_t *sample);

/**
 * @brief Creates a writer for data of the processor itself, only allowed in the function "create"
 *
 * The "Output" element must specify the name of the topic.
 *
 * @param[in] output  the output
 * @param[in] desc    descriptor generated by idlc, must remain valid while the plugin is loaded
 * @param[in] qos     QoS of the writer, which the "Output" element can change. NULL for the defaults.
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_output_set_type (dds_router_output_t *output, const dds_topic_descriptor_t *desc, const dds_qos_t *qos);

/**
 * @brief Writes data of the type specified with dds_router_output_set_type
 *
 * @param[in] output  the output
 * @param[in] data    the data, only the key is needed if DDS_ROUTER_STATUS_DATA isn't set
 * @param[in] status  what to do, a combination of the DDS_ROUTER_STATUS values
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_output_write (dds_router_output_t *output, const void *data, uint32_t status);

/** @} */

#if defined (__cplusplus)
}
#endif

#endif /* DDS_ROUTER_PLUGIN_H */
