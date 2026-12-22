// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include "std_transforms.h"

DDS_ROUTER_DECLARE_PLUGIN (std_transforms);

dds_return_t std_transforms_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  dds_return_t rc;
  if (abi_version != DDS_ROUTER_ABI_VERSION)
    return DDS_RETCODE_UNSUPPORTED;
  if ((rc = dds_router_params_check (params, "type library", "")) != DDS_RETCODE_OK ||
      (rc = dds_router_register_transform (registry, "TopicRename", &topic_rename_ops, sizeof (topic_rename_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_transform (registry, "Partition", &partition_ops, sizeof (partition_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_transform (registry, "Qos", &qos_ops, sizeof (qos_ops))) != DDS_RETCODE_OK)
    return rc;
  return DDS_RETCODE_OK;
}
