// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <string.h>

#include "std_transforms.h"

/* <Partition>
     <Map from="" to="default"/>
     <Map from="robot*" to="fleet/\1"/>
     <Prefix>${source.name}/</Prefix>
     <Postfix>_x</Postfix>
   </Partition>

   Each partition of the writer is replaced by the first Map that matches, if there is one. Then all
   get the prefix and postfix. The default partition is the one with an empty name. */

static dds_return_t partition_create (const dds_router_params_t *params, void **state)
{
  dds_return_t rc;
  if ((rc = dds_router_params_check (params, "", "Map Prefix Postfix")) != DDS_RETCODE_OK)
    return rc;
  const dds_router_params_t *child;
  uint32_t n = 0, n_prefix = 0, n_postfix = 0;
  for (; (child = dds_router_params_child (params, n)) != NULL; n++)
  {
    if (strcmp (dds_router_params_name (child), "Map") != 0)
    {
      uint32_t *count = (strcmp (dds_router_params_name (child), "Prefix") == 0) ? &n_prefix : &n_postfix;
      if (++*count > 1)
        return dds_router_params_error (child, "specified more than once");
      if ((rc = dds_router_params_check (child, "", "")) != DDS_RETCODE_OK)
        return rc;
      continue;
    }
    if ((rc = dds_router_params_check (child, "from to", "")) != DDS_RETCODE_OK)
      return rc;
    const char *from = dds_router_params_attr (child, "from"), *to = dds_router_params_attr (child, "to");
    if (from == NULL || to == NULL)
      return dds_router_params_error (child, "requires attributes \"from\" and \"to\"");
    if ((rc = check_replacement (child, from, to)) != DDS_RETCODE_OK)
      return rc;
  }
  if (n == 0)
    return dds_router_params_error (params, "requires at least one of the elements \"Map\", \"Prefix\" and \"Postfix\"");
  /* the parameters are all there is, and these are not changed */
  *state = (void *) params;
  return DDS_RETCODE_OK;
}

static char *change_partition (const dds_router_params_t *params, const dds_router_endpoint_t *endpoint, const char *partition)
{
  char *mapped = NULL, *prefix = NULL, *postfix = NULL;
  const dds_router_params_t *child;
  for (uint32_t i = 0; (child = dds_router_params_child (params, i)) != NULL; i++)
  {
    const char *name = dds_router_params_name (child);
    if (strcmp (name, "Prefix") == 0)
      prefix = dds_router_endpoint_expand (endpoint, dds_router_params_text (child));
    else if (strcmp (name, "Postfix") == 0)
      postfix = dds_router_endpoint_expand (endpoint, dds_router_params_text (child));
    else if (mapped == NULL)
    {
      char *to = dds_router_endpoint_expand (endpoint, dds_router_params_attr (child, "to"));
      mapped = replace_pattern (dds_router_params_attr (child, "from"), to, partition);
      dds_free (to);
    }
  }
  char *result = concat (prefix ? prefix : "", mapped ? mapped : partition, postfix ? postfix : "");
  dds_free (mapped);
  dds_free (prefix);
  dds_free (postfix);
  return result;
}

static dds_router_verdict_t partition_on_endpoint (void *state, dds_router_endpoint_t *endpoint)
{
  dds_qos_t *qos = dds_router_endpoint_qos (endpoint);
  uint32_t n = 0;
  char **partitions = NULL;
  (void) dds_qget_partition (qos, &n, &partitions);
  /* none is the same as the default one */
  const uint32_t n_new = n ? n : 1;
  char **new_partitions = dds_alloc (n_new * sizeof (*new_partitions));
  for (uint32_t i = 0; i < n_new; i++)
    new_partitions[i] = change_partition (state, endpoint, n ? partitions[i] : "");
  dds_qset_partition (qos, n_new, (const char **) new_partitions);
  for (uint32_t i = 0; i < n_new; i++)
    dds_free (new_partitions[i]);
  dds_free (new_partitions);
  for (uint32_t i = 0; i < n; i++)
    dds_free (partitions[i]);
  dds_free (partitions);
  return DDS_ROUTER_PASS;
}

const dds_router_transform_ops_t partition_ops = {
  .flags = DDS_ROUTER_MODIFIES,
  .create = partition_create,
  .on_endpoint = partition_on_endpoint
};
