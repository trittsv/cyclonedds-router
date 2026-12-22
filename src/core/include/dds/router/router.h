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
 * @returns Version as a string, e.g. "0.1.0"
 */
DDS_ROUTER_EXPORT const char *dds_router_version (void);

#if defined (__cplusplus)
}
#endif

#endif /* DDS_ROUTER_ROUTER_H */
