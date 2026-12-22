// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include "std_processors.h"

DDS_ROUTER_DECLARE_PLUGIN (std_processors);

dds_return_t std_processors_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  dds_return_t rc;
  if (abi_version != DDS_ROUTER_ABI_VERSION)
    return DDS_RETCODE_UNSUPPORTED;
  if ((rc = dds_router_params_check (params, "type library", "")) != DDS_RETCODE_OK)
    return rc;
  return dds_router_register_processor (registry, "Latest", &latest_ops, sizeof (latest_ops));
}
