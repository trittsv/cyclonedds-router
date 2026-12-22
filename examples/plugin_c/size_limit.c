// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Example of a plugin: drops samples that are too large.

     <Plugins>
       <Plugin type="size_limit"/>
     </Plugins>
     ...
     <Route name="uplink" from="vehicle" to="cloud">
       <SizeLimit bytes="10000"/>
     </Route>

   It works for all types because it doesn't look at the contents. */

#include <stdlib.h>

#include "dds/router/plugin.h"

struct size_limit {
  size_t max_size;
};

static dds_return_t size_limit_create (const dds_router_params_t *params, void **state)
{
  if (dds_router_params_check (params, "bytes", "") != DDS_RETCODE_OK)
    return DDS_RETCODE_BAD_PARAMETER;
  const char *bytes = dds_router_params_attr (params, "bytes");
  const long value = bytes ? strtol (bytes, NULL, 10) : 0;
  if (value <= 0)
    return dds_router_params_error (params, "requires an attribute \"bytes\" with a positive number");
  struct size_limit *s = malloc (sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  s->max_size = (size_t) value;
  *state = s;
  return DDS_RETCODE_OK;
}

static void size_limit_destroy (void *state)
{
  free (state);
}

static dds_router_verdict_t size_limit_on_sample (void *state, dds_router_sample_t *sample)
{
  const struct size_limit *s = state;
  const void *data;
  size_t size;
  /* always forward those that dispose or unregister an instance without having data */
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA))
    return DDS_ROUTER_PASS;
  if (dds_router_sample_get_cdr (sample, &data, &size) != DDS_RETCODE_OK)
    return DDS_ROUTER_PASS;
  return (size <= s->max_size) ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}

static const dds_router_transform_ops_t size_limit_ops = {
  .flags = 0, /* it doesn't change anything, so it can also be used in a mesh */
  .create = size_limit_create,
  .destroy = size_limit_destroy,
  .on_sample = size_limit_on_sample
};

DDS_ROUTER_DECLARE_PLUGIN (size_limit);

dds_return_t size_limit_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  (void) params;
  if (abi_version != DDS_ROUTER_ABI_VERSION)
    return DDS_RETCODE_UNSUPPORTED;
  return dds_router_register_transform (registry, "SizeLimit", &size_limit_ops, sizeof (size_limit_ops));
}
