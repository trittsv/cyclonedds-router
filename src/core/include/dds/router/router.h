// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS_ROUTER_ROUTER_H
#define DDS_ROUTER_ROUTER_H

#include <stdint.h>

#include "dds/dds.h"
#include "dds/router/export.h"
#include "dds/router/version.h"

#if defined (__cplusplus)
extern "C" {
#endif

/**
 * @brief Returns the version of the router library in use
 *
 * This can differ from DDS_ROUTER_VERSION, which is the version that was compiled against.
 *
 * @returns Version as a string, e.g. "11.1.0"
 */
DDS_ROUTER_EXPORT const char *dds_router_version (void);

/** A router, functions for the same one must not be called at the same time */
typedef struct dds_router dds_router_t;

/**
 * @brief Creates a router from its configuration
 *
 * This only loads the plugins and validates the configuration, nothing happens in any DDS domain until it is
 * started. Errors are logged using the log functions of Cyclone DDS.
 *
 * @param[out] router     the new router
 * @param[in]  n_sources  number of sources
 * @param[in]  sources    each is the name of a file, optionally preceded by "file://", or XML starting
 *                        with a '<'. The domains and routes of all of them are combined.
 *
 * @returns DDS_RETCODE_OK, or an error code if the configuration is invalid
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_create (dds_router_t **router, uint32_t n_sources, const char * const *sources);

/**
 * @brief Starts forwarding data
 *
 * This creates the domains in Cyclone DDS, which must not exist in the process yet. Their
 * configuration only comes from that of the router, CYCLONEDDS_URI is not used.
 *
 * @param[in] router  the router
 *
 * @returns DDS_RETCODE_OK, or an error code in which case the router is not running
 */
DDS_ROUTER_EXPORT dds_return_t dds_router_start (dds_router_t *router);

/**
 * @brief Stops forwarding data and deletes the domains, it can be started again
 *
 * @param[in] router  the router
 */
DDS_ROUTER_EXPORT void dds_router_stop (dds_router_t *router);

/**
 * @brief Stops the router if needed, then frees it
 *
 * @param[in] router  the router
 */
DDS_ROUTER_EXPORT void dds_router_delete (dds_router_t *router);

#if defined (__cplusplus)
}
#endif

#endif /* DDS_ROUTER_ROUTER_H */
