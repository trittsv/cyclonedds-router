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

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/threads.h"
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

/* <Sum>: for the type RouterTest::Keyed. Writes the sum of all values received so far to the output "sum",
   with the instance being that of the input ("1" or "2"). Disposes it if the source writer disposes its
   instance, and unregisters it if the source writer is lost. Also forwards the samples to the output
   "copy" if there is one, but only when the source writer is lost. */

struct sum {
  dds_router_output_t *sum, *copy;
  int32_t value;
  uint32_t n_samples;
  dds_router_sample_t *samples[16];
};

static dds_return_t sum_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_router_output_t *output = dds_router_processor_find_output (processor, "sum");
  if (output == NULL)
    return dds_router_params_error (params, "no sum");
  if (dds_router_output_write (output, &(RouterTest_Keyed) { 0 }, DDS_ROUTER_STATUS_DATA) != DDS_RETCODE_PRECONDITION_NOT_MET)
    return DDS_RETCODE_ERROR;
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_durability (qos, DDS_DURABILITY_TRANSIENT_LOCAL);
  dds_qset_writer_data_lifecycle (qos, false);
  const dds_return_t rc = dds_router_output_set_type (output, &RouterTest_Keyed_desc, qos);
  dds_delete_qos (qos);
  if (rc != DDS_RETCODE_OK)
    return rc;
  struct sum *s = calloc (1, sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  s->sum = output;
  s->copy = dds_router_processor_find_output (processor, "copy");
  *state = s;
  return DDS_RETCODE_OK;
}

static uint32_t sum_id (const dds_router_input_t *input)
{
  return (uint32_t) strtoul (dds_router_input_name (input), NULL, 10);
}

static void sum_on_sample (void *state, const dds_router_input_t *input, dds_router_sample_t *sample)
{
  struct sum *s = state;
  const void *data;
  if (dds_router_sample_get (sample, &RouterTest_Keyed_desc, &data) != DDS_RETCODE_OK)
    return;
  s->value += ((const RouterTest_Keyed *) data)->value;
  const RouterTest_Keyed sum = { .id = sum_id (input), .value = s->value };
  if (dds_router_output_write (s->sum, &sum, dds_router_sample_status (sample)) != DDS_RETCODE_OK)
    abort ();
  if (s->copy && s->n_samples < sizeof (s->samples) / sizeof (s->samples[0]))
    s->samples[s->n_samples++] = dds_router_sample_copy (sample);
}

static void sum_on_source_lost (void *state, const dds_router_input_t *input, dds_instance_handle_t writer)
{
  struct sum *s = state;
  const RouterTest_Keyed key = { .id = sum_id (input) };
  (void) dds_router_output_write (s->sum, &key, DDS_ROUTER_STATUS_UNREGISTER);
  for (uint32_t i = 0; i < s->n_samples; i++)
    if (dds_router_sample_source_writer (s->samples[i]) == writer && dds_router_output_forward (s->copy, s->samples[i]) != DDS_RETCODE_OK)
      abort ();
}

static void sum_destroy (void *state)
{
  struct sum *s = state;
  for (uint32_t i = 0; i < s->n_samples; i++)
  {
    /* the data must still be accessible, but the source writers are gone */
    const void *data;
    if (dds_router_sample_get (s->samples[i], &RouterTest_Keyed_desc, &data) != DDS_RETCODE_OK ||
        dds_router_output_forward (s->copy, s->samples[i]) != DDS_RETCODE_ALREADY_DELETED)
      abort ();
    dds_router_sample_free (s->samples[i]);
  }
  free (s);
}

static const dds_router_processor_ops_t sum_ops = {
  .create = sum_create,
  .destroy = sum_destroy,
  .on_sample = sum_on_sample,
  .on_source_lost = sum_on_source_lost
};

/* <Wake name="..."> wakes itself up from a thread of its own, while holding a lock that all functions need.
   It writes the number of times to the output, but at most 1000. <Wake fail="..."> can't be started. */

struct wake {
  dds_router_processor_t *processor;
  dds_router_output_t *output;
  bool fail, started;
  ddsrt_thread_t thread;
  ddsrt_mutex_t lock;
  bool stop;
  int32_t value;
};

static dds_return_t wake_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_router_output_t *output = dds_router_processor_output (processor, 0);
  const dds_return_t rc = dds_router_output_set_type (output, &RouterTest_Keyed_desc, NULL);
  if (rc != DDS_RETCODE_OK)
    return rc;
  struct wake *s = calloc (1, sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  s->processor = processor;
  s->output = output;
  s->fail = dds_router_params_attr (params, "fail") != NULL;
  ddsrt_mutex_init (&s->lock);
  /* not a problem that it isn't running yet, and it never will if only validating */
  dds_router_processor_wake (processor);
  *state = s;
  return DDS_RETCODE_OK;
}

static uint32_t wake_thread (void *arg)
{
  struct wake *s = arg;
  ddsrt_mutex_lock (&s->lock);
  while (!s->stop)
  {
    if (s->value < 1000)
      s->value++;
    dds_router_processor_wake (s->processor);
    ddsrt_mutex_unlock (&s->lock);
    dds_sleepfor (DDS_USECS (100));
    ddsrt_mutex_lock (&s->lock);
  }
  ddsrt_mutex_unlock (&s->lock);
  return 0;
}

static dds_return_t wake_start (void *state)
{
  struct wake *s = state;
  ddsrt_threadattr_t attr;
  if (s->fail)
    return DDS_RETCODE_NO_CONNECTION;
  ddsrt_threadattr_init (&attr);
  const dds_return_t rc = ddsrt_thread_create (&s->thread, "wake", &attr, wake_thread, s);
  s->started = (rc == DDS_RETCODE_OK);
  return rc;
}

static void wake_on_wake (void *state)
{
  struct wake *s = state;
  if (!s->started)
    abort ();
  ddsrt_mutex_lock (&s->lock);
  const RouterTest_Keyed data = { .id = 1, .value = s->value };
  ddsrt_mutex_unlock (&s->lock);
  if (dds_router_output_write (s->output, &data, DDS_ROUTER_STATUS_DATA) != DDS_RETCODE_OK)
    abort ();
}

static void wake_destroy (void *state)
{
  struct wake *s = state;
  if (s->started)
  {
    ddsrt_mutex_lock (&s->lock);
    s->stop = true;
    ddsrt_mutex_unlock (&s->lock);
    (void) ddsrt_thread_join (s->thread, NULL);
  }
  dds_router_processor_wake (s->processor);
  ddsrt_mutex_destroy (&s->lock);
  free (s);
}

static const dds_router_processor_ops_t wake_ops = {
  .create = wake_create,
  .destroy = wake_destroy,
  .start = wake_start,
  .on_wake = wake_on_wake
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
      (rc = dds_router_register_transform (registry, "DropOdd", &drop_odd_ops, sizeof (drop_odd_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_processor (registry, "Sum", &sum_ops, sizeof (sum_ops))) != DDS_RETCODE_OK ||
      (rc = dds_router_register_processor (registry, "Wake", &wake_ops, sizeof (wake_ops))) != DDS_RETCODE_OK)
    return rc;
  return DDS_RETCODE_OK;
}
