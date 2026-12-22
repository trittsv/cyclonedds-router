// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Components for testing the interface for plugins */

#include <stdlib.h>
#include <string.h>

#include "dds/router/plugin.h"

/* <SetValue value="..."/>: replaces the last 4 bytes of the data, <SetValue topic="..."> drops all
   writers of a topic */

struct set_value {
  int32_t value;
  const char *drop_topic;
};

static dds_return_t set_value_create (const dds_router_params_t *params, void **state)
{
  const char *value = dds_router_params_attr (params, "value");
  struct set_value *s = malloc (sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  s->value = value ? (int32_t) strtol (value, NULL, 10) : 0;
  s->drop_topic = dds_router_params_attr (params, "drop_topic");
  *state = s;
  return DDS_RETCODE_OK;
}

static dds_router_verdict_t set_value_on_endpoint (void *state, dds_router_endpoint_t *endpoint)
{
  const struct set_value *s = state;
  return (s->drop_topic && strcmp (s->drop_topic, dds_router_endpoint_source_topic (endpoint)) == 0) ? DDS_ROUTER_DROP : DDS_ROUTER_PASS;
}

static dds_router_verdict_t set_value_on_sample (void *state, dds_router_sample_t *sample)
{
  const struct set_value *s = state;
  const void *data;
  size_t size;
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA) || dds_router_sample_get_cdr (sample, &data, &size) != DDS_RETCODE_OK)
    return DDS_ROUTER_PASS;
  unsigned char *copy = malloc (size);
  if (copy == NULL)
    return DDS_ROUTER_DROP;
  memcpy (copy, data, size);
  memcpy (copy + size - sizeof (s->value), &s->value, sizeof (s->value));
  const dds_return_t rc = dds_router_sample_set_cdr (sample, copy, size);
  free (copy);
  return (rc == DDS_RETCODE_OK) ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}

static const dds_router_transform_ops_t set_value_ops = {
  .flags = DDS_ROUTER_MODIFIES,
  .create = set_value_create,
  .destroy = free,
  .on_endpoint = set_value_on_endpoint,
  .on_sample = set_value_on_sample
};

DDS_ROUTER_DECLARE_PLUGIN (test_plugin);

dds_return_t test_plugin_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  (void) abi_version;
  const char *mode = dds_router_params_attr (params, "mode");
  if (mode && strcmp (mode, "refuse") == 0)
    return DDS_RETCODE_UNSUPPORTED;
  if (mode && strcmp (mode, "unknown_flag") == 0)
  {
    dds_router_transform_ops_t ops = set_value_ops;
    ops.flags = 1u << 31;
    return dds_router_register_transform (registry, "SetValue", &ops, sizeof (ops));
  }
  return dds_router_register_transform (registry, "SetValue", &set_value_ops, sizeof (set_value_ops));
}
