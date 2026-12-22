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

struct dds__router_pipeline {
  struct dds__router_domain_info source;
  struct dds__router_domain_info target;
  uint32_t n;
  struct instance {
    const struct dds_router_transform_ops *ops;
    void *state;
  } instances[];
};

dds_return_t dds__router_pipeline_new (struct dds__router_pipeline **pipeline, const struct dds_router_registry *registry, uint32_t n_components, struct dds_router_params * const *components, const struct dds__router_domain_info *source, const struct dds__router_domain_info *target)
{
  struct dds__router_pipeline *p = ddsrt_calloc (1, sizeof (*p) + n_components * sizeof (p->instances[0]));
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
  ddsrt_free (pipeline);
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
  for (uint32_t i = 0; i < pipeline->n; i++)
  {
    const struct instance *inst = &pipeline->instances[i];
    if (inst->ops->on_sample && inst->ops->on_sample (inst->state, sample) != DDS_ROUTER_PASS)
      return DDS_ROUTER_DROP;
  }
  return DDS_ROUTER_PASS;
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

dds_return_t dds_router_sample_set_cdr (dds_router_sample_t *sample, const void *data, size_t size)
{
  if (data == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  struct ddsi_serdata *sd = dds__router_serdata_with_payload (sample->serdata, data, size);
  if (sd == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  ddsi_serdata_unref (sample->serdata);
  sample->serdata = sd;
  return DDS_RETCODE_OK;
}
