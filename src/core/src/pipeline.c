// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <stdio.h>
#include <string.h>

#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/string.h"

#include "dds__router_pipeline.h"
#include "dds__router_sertype.h"

/* Types for descriptors that are part of a plugin, created when these are first used */
struct types {
  uint32_t n;
  struct dds__router_type **types;
};

struct dds__router_pipeline {
  struct dds__router_domain_info source;
  struct dds__router_domain_info target;
  bool needs_type;
  struct types *types;
  uint32_t n;
  struct instance {
    const struct dds_router_transform_ops *ops;
    void *state;
  } instances[];
};

dds_return_t dds__router_pipeline_new (struct dds__router_pipeline **pipeline, const struct dds_router_registry *registry, uint32_t n_components, struct dds_router_params * const *components, const struct dds__router_domain_info *source, const struct dds__router_domain_info *target)
{
  struct dds__router_pipeline *p = ddsrt_calloc (1, sizeof (*p) + n_components * sizeof (p->instances[0]));
  p->types = ddsrt_calloc (1, sizeof (*p->types));
  p->source = *source;
  p->target = *target;
  for (uint32_t i = 0; i < n_components; i++)
  {
    struct instance *inst = &p->instances[i];
    dds_return_t rc = DDS_RETCODE_OK;
    if ((inst->ops = dds__router_registry_find (registry, components[i]->name)) == NULL)
      rc = dds_router_params_error (components[i], "unknown component, is its plugin loaded?");
    else if (inst->ops->create && (rc = inst->ops->create (components[i], &inst->state)) != DDS_RETCODE_OK)
      (void) dds_router_params_error (components[i], "can't be created");
    if (rc != DDS_RETCODE_OK)
    {
      dds__router_pipeline_free (p);
      return rc;
    }
    p->n++;
    if (inst->ops->flags & DDS_ROUTER_NEEDS_TYPE)
      p->needs_type = true;
  }
  *pipeline = p;
  return DDS_RETCODE_OK;
}

void dds__router_pipeline_free (struct dds__router_pipeline *pipeline)
{
  if (pipeline == NULL)
    return;
  for (uint32_t i = 0; i < pipeline->n; i++)
    if (pipeline->instances[i].ops->destroy)
      pipeline->instances[i].ops->destroy (pipeline->instances[i].state);
  for (uint32_t i = 0; i < pipeline->types->n; i++)
    dds__router_type_free (pipeline->types->types[i]);
  ddsrt_free (pipeline->types->types);
  ddsrt_free (pipeline->types);
  ddsrt_free (pipeline);
}

bool dds__router_pipeline_needs_type (const struct dds__router_pipeline *pipeline)
{
  return pipeline != NULL && pipeline->needs_type;
}

static void free_data (struct dds_router_sample *sample)
{
  if (sample->data)
    dds__router_type_free_sample (sample->data_type, sample->data);
  sample->data = NULL;
}

dds_router_verdict_t dds__router_pipeline_endpoint (const struct dds__router_pipeline *pipeline, struct dds_router_endpoint *endpoint)
{
  endpoint->pipeline = pipeline;
  for (uint32_t i = 0; i < pipeline->n; i++)
  {
    const struct instance *inst = &pipeline->instances[i];
    if (inst->ops->on_endpoint && inst->ops->on_endpoint (inst->state, endpoint) != DDS_ROUTER_PASS)
      return DDS_ROUTER_DROP;
  }
  return DDS_ROUTER_PASS;
}

dds_router_verdict_t dds__router_pipeline_sample (const struct dds__router_pipeline *pipeline, struct dds_router_sample *sample)
{
  dds_router_verdict_t verdict = DDS_ROUTER_PASS;
  sample->pipeline = pipeline;
  sample->data = NULL;
  for (uint32_t i = 0; i < pipeline->n && verdict == DDS_ROUTER_PASS; i++)
  {
    const struct instance *inst = &pipeline->instances[i];
    if (inst->ops->on_sample)
      verdict = inst->ops->on_sample (inst->state, sample);
  }
  free_data (sample);
  return verdict;
}

/*** public interface: endpoints ***/

const char *dds_router_endpoint_source_topic (const dds_router_endpoint_t *endpoint)
{
  return endpoint->source_topic;
}

const char *dds_router_endpoint_type_name (const dds_router_endpoint_t *endpoint)
{
  return endpoint->type_name;
}

const dds_topic_descriptor_t *dds_router_endpoint_type (const dds_router_endpoint_t *endpoint)
{
  return endpoint->type ? endpoint->type->desc : NULL;
}

const char *dds_router_endpoint_topic (const dds_router_endpoint_t *endpoint)
{
  return endpoint->topic;
}

dds_return_t dds_router_endpoint_set_topic (dds_router_endpoint_t *endpoint, const char *name)
{
  if (name == NULL || *name == 0)
    return DDS_RETCODE_BAD_PARAMETER;
  char *copy = ddsrt_strdup (name);
  ddsrt_free (endpoint->topic);
  endpoint->topic = copy;
  return DDS_RETCODE_OK;
}

dds_qos_t *dds_router_endpoint_qos (dds_router_endpoint_t *endpoint)
{
  return endpoint->qos;
}

char *dds_router_endpoint_expand (const dds_router_endpoint_t *endpoint, const char *str)
{
  return dds__router_expand_route (str, &endpoint->pipeline->source, &endpoint->pipeline->target);
}

/*** public interface: samples ***/

uint32_t dds_router_sample_status (const dds_router_sample_t *sample)
{
  const struct ddsi_serdata *sd = sample->serdata;
  return (sd->kind == SDK_DATA ? DDS_ROUTER_STATUS_DATA : 0) |
    ((sd->statusinfo & DDSI_STATUSINFO_DISPOSE) ? DDS_ROUTER_STATUS_DISPOSE : 0) |
    ((sd->statusinfo & DDSI_STATUSINFO_UNREGISTER) ? DDS_ROUTER_STATUS_UNREGISTER : 0);
}

dds_time_t dds_router_sample_source_timestamp (const dds_router_sample_t *sample)
{
  return sample->serdata->timestamp.v;
}

const char *dds_router_sample_source_topic (const dds_router_sample_t *sample)
{
  return sample->source_topic;
}

const char *dds_router_sample_type_name (const dds_router_sample_t *sample)
{
  return sample->type_name;
}

dds_return_t dds_router_sample_get_cdr (const dds_router_sample_t *sample, const void **data, size_t *size)
{
  if (!dds__router_serdata_has_payload (sample->serdata))
    return DDS_RETCODE_NO_DATA;
  *data = dds__router_serdata_payload (sample->serdata, size);
  return DDS_RETCODE_OK;
}

static void set_serdata (struct dds_router_sample *sample, struct ddsi_serdata *sd)
{
  free_data (sample);
  ddsi_serdata_unref (sample->serdata);
  sample->serdata = sd;
}

dds_return_t dds_router_sample_set_cdr (dds_router_sample_t *sample, const void *data, size_t size)
{
  if (data == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  struct ddsi_serdata *sd = dds__router_serdata_with_payload (sample->serdata, data, size);
  if (sd == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  set_serdata (sample, sd);
  return DDS_RETCODE_OK;
}

const dds_topic_descriptor_t *dds_router_sample_type (const dds_router_sample_t *sample)
{
  return sample->type ? sample->type->desc : NULL;
}

static dds_return_t get_type (const struct dds_router_sample *sample, const dds_topic_descriptor_t *desc, const struct dds__router_type **type)
{
  if (desc == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (sample->type && sample->type->desc == desc)
  {
    *type = sample->type;
    return DDS_RETCODE_OK;
  }
  struct types *types = sample->pipeline->types;
  uint32_t i = 0;
  while (i < types->n && types->types[i]->desc != desc)
    i++;
  if (i == types->n)
  {
    struct dds__router_type *new_type = dds__router_type_new (desc);
    if (new_type == NULL)
      return DDS_RETCODE_BAD_PARAMETER;
    types->types = ddsrt_realloc (types->types, (types->n + 1) * sizeof (*types->types));
    types->types[types->n++] = new_type;
  }
  *type = types->types[i];
  return dds__router_type_matches (*type, sample->type_name, sample->type_info) ? DDS_RETCODE_OK : DDS_RETCODE_PRECONDITION_NOT_MET;
}

dds_return_t dds_router_sample_get (dds_router_sample_t *sample, const dds_topic_descriptor_t *desc, const void **data)
{
  const struct dds__router_type *type;
  dds_return_t rc = get_type (sample, desc, &type);
  if (rc != DDS_RETCODE_OK)
    return rc;
  if (!dds__router_serdata_has_payload (sample->serdata))
    return DDS_RETCODE_NO_DATA;
  if (sample->data == NULL || sample->data_type != type)
  {
    size_t size;
    void *new_data;
    const void *cdr = dds__router_serdata_payload (sample->serdata, &size);
    if ((rc = dds__router_type_read (type, sample->serdata->kind, cdr, (uint32_t) size, &new_data)) != DDS_RETCODE_OK)
      return rc;
    free_data (sample);
    sample->data = new_data;
    sample->data_type = type;
  }
  *data = sample->data;
  return DDS_RETCODE_OK;
}

dds_return_t dds_router_sample_set (dds_router_sample_t *sample, const dds_topic_descriptor_t *desc, const void *data)
{
  const struct dds__router_type *type;
  dds_return_t rc;
  if (data == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if ((rc = get_type (sample, desc, &type)) != DDS_RETCODE_OK)
    return rc;
  if (sample->serdata->kind != SDK_DATA)
    return DDS_RETCODE_NO_DATA;
  size_t size;
  unsigned char *cdr;
  if ((rc = dds__router_type_write (type, dds__router_serdata_payload (sample->serdata, &size), data, &cdr, &size)) != DDS_RETCODE_OK)
    return rc;
  struct ddsi_serdata *sd = dds__router_serdata_with_payload (sample->serdata, cdr, size);
  ddsrt_free (cdr);
  if (sd == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (desc->m_nkeys > 0 && !dds__router_serdata_equal_key (&type->cdr, sample->serdata, sd))
  {
    ddsi_serdata_unref (sd);
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  }
  set_serdata (sample, sd);
  return DDS_RETCODE_OK;
}
