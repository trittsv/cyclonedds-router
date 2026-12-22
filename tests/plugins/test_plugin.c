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

#include "TestTypes.h"
#include "TestTypesNoTypeInfo.h"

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

/* <AddOne/>: increments the value, for the type RouterTest::Keyed, or RouterTestNoTypeInfo::LongKey for
   which there is no type information. Everything else is dropped. */

static dds_router_verdict_t add_one_on_sample (void *state, dds_router_sample_t *sample)
{
  const void *data;
  dds_return_t rc;
  (void) state;
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA))
  {
    /* there still is a key, but this can't be changed */
    if ((rc = dds_router_sample_get (sample, &RouterTest_Keyed_desc, &data)) != DDS_RETCODE_OK)
      return DDS_ROUTER_DROP;
    const RouterTest_Keyed *key = data;
    if (key->id != 1 || key->value != 0 || dds_router_sample_set (sample, &RouterTest_Keyed_desc, key) != DDS_RETCODE_NO_DATA)
      return DDS_ROUTER_DROP;
    return DDS_ROUTER_PASS;
  }
  if ((rc = dds_router_sample_get (sample, &RouterTest_Keyed_desc, &data)) == DDS_RETCODE_OK)
  {
    RouterTest_Keyed copy = *(const RouterTest_Keyed *) data;
    copy.id++;
    if (dds_router_sample_set (sample, &RouterTest_Keyed_desc, &copy) != DDS_RETCODE_PRECONDITION_NOT_MET)
      return DDS_ROUTER_DROP;
    copy.id--;
    copy.value++;
    rc = dds_router_sample_set (sample, &RouterTest_Keyed_desc, &copy);
  }
  else if (rc == DDS_RETCODE_PRECONDITION_NOT_MET &&
    (rc = dds_router_sample_get (sample, &RouterTestNoTypeInfo_LongKey_desc, &data)) == DDS_RETCODE_OK)
  {
    RouterTestNoTypeInfo_LongKey copy = *(const RouterTestNoTypeInfo_LongKey *) data;
    copy.value++;
    rc = dds_router_sample_set (sample, &RouterTestNoTypeInfo_LongKey_desc, &copy);
  }
  return (rc == DDS_RETCODE_OK) ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}

static const dds_router_transform_ops_t add_one_ops = {
  .flags = DDS_ROUTER_MODIFIES,
  .on_sample = add_one_on_sample
};

/* <DropOdd/>: drops samples for which the value is odd. It only uses the type that the router provides,
   and relies on the value being the last field. */

static dds_router_verdict_t drop_odd_on_endpoint (void *state, dds_router_endpoint_t *endpoint)
{
  (void) state;
  const dds_topic_descriptor_t *desc = dds_router_endpoint_type (endpoint);
  if (desc == NULL || strcmp (desc->m_typename, dds_router_endpoint_type_name (endpoint)) != 0)
    abort ();
  return DDS_ROUTER_PASS;
}

static dds_router_verdict_t drop_odd_on_sample (void *state, dds_router_sample_t *sample)
{
  (void) state;
  const dds_topic_descriptor_t *desc = dds_router_sample_type (sample);
  const void *data;
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA))
    return DDS_ROUTER_PASS;
  if (dds_router_sample_get (sample, desc, &data) != DDS_RETCODE_OK)
    return DDS_ROUTER_DROP;
  const size_t offset = (strstr (desc->m_typename, "LongKey") != NULL) ? sizeof (char *) : desc->m_size - sizeof (int32_t);
  int32_t value;
  memcpy (&value, (const char *) data + offset, sizeof (value));
  return (value % 2 == 0) ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}

static const dds_router_transform_ops_t drop_odd_ops = {
  .flags = DDS_ROUTER_NEEDS_TYPE,
  .on_endpoint = drop_odd_on_endpoint,
  .on_sample = drop_odd_on_sample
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
  dds_return_t rc;
  if (mode && strcmp (mode, "types") == 0 &&
      ((rc = dds_router_register_type (registry, &RouterTestNoTypeInfo_Keyed_desc)) != DDS_RETCODE_OK ||
       (rc = dds_router_register_type (registry, &RouterTestNoTypeInfo_LongKey_desc)) != DDS_RETCODE_OK))
    return rc;
  if (mode && strcmp (mode, "duplicate_type") == 0 &&
      ((rc = dds_router_register_type (registry, &RouterTest_Keyed_desc)) != DDS_RETCODE_OK ||
       (rc = dds_router_register_type (registry, &RouterTest_Keyed_desc)) != DDS_RETCODE_OK))
    return rc;
  if ((rc = dds_router_register_transform (registry, "SetValue", &set_value_ops, sizeof (set_value_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_transform (registry, "AddOne", &add_one_ops, sizeof (add_one_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_transform (registry, "DropOdd", &drop_odd_ops, sizeof (drop_odd_ops))) != DDS_RETCODE_OK)
    return rc;
  return DDS_RETCODE_OK;
}
