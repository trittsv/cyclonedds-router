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

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/string.h"

#include "dds__router_pipeline.h"

struct dds__router_pipeline {
  struct dds__router_domain_info source;
  struct dds__router_domain_info target;
  bool needs_type;
  struct dds__router_types *types; /* changes even if the pipeline is const */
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
  dds__router_types_fini (pipeline->types);
  ddsrt_free (pipeline->types);
  ddsrt_free (pipeline);
}

bool dds__router_pipeline_needs_type (const struct dds__router_pipeline *pipeline)
{
  return pipeline != NULL && pipeline->needs_type;
}

void dds__router_pipeline_set_source (struct dds__router_pipeline *pipeline, const struct dds__router_domain_info *source)
{
  pipeline->source = *source;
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
  sample->types = pipeline->types;
  sample->data = NULL;
  for (uint32_t i = 0; i < pipeline->n && verdict == DDS_ROUTER_PASS; i++)
  {
    const struct instance *inst = &pipeline->instances[i];
    if (inst->ops->on_sample)
      verdict = inst->ops->on_sample (inst->state, sample);
  }
  dds__router_sample_free_data (sample);
  return verdict;
}

/*** public interface ***/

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
