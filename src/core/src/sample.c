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

#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/static_assert.h"
#include "dds/ddsrt/string.h"

#include "dds__router_sample.h"
#include "dds__router_sertype.h"

struct dds__router_source *dds__router_source_new (const dds_builtintopic_endpoint_t *ep, dds_instance_handle_t writer, bool has_key, struct dds__router_type *type, const struct dds__router_domain_info *domain)
{
  struct dds__router_source *s = ddsrt_malloc (sizeof (*s));
  const ddsi_typeinfo_t *type_info = dds__router_get_type_info (ep);
  ddsrt_atomic_st32 (&s->refc, 1);
  s->writer = writer;
  s->domain = *domain;
  s->topic_name = ddsrt_strdup (ep->topic_name);
  s->type_name = ddsrt_strdup (ep->type_name);
  s->has_key = has_key;
  s->type = type ? dds__router_type_ref (type) : NULL;
  s->type_info = type_info ? ddsi_typeinfo_dup (type_info) : NULL;
  s->qos = dds_create_qos ();
  (void) dds_copy_qos (s->qos, ep->qos);
  s->lost = false;
  return s;
}

void dds__router_source_unref (struct dds__router_source *source)
{
  if (source == NULL || ddsrt_atomic_dec32_nv (&source->refc) > 0)
    return;
  ddsrt_free (source->topic_name);
  ddsrt_free (source->type_name);
  dds__router_type_free (source->type);
  if (source->type_info)
    ddsi_typeinfo_free (source->type_info);
  dds_delete_qos (source->qos);
  ddsrt_free (source);
}

void dds__router_types_fini (struct dds__router_types *types)
{
  for (uint32_t i = 0; i < types->n; i++)
    dds__router_type_free (types->types[i]);
  ddsrt_free (types->types);
}

void dds__router_sample_free_data (struct dds_router_sample *sample)
{
  if (sample->data)
    dds__router_type_free_sample (sample->data_type, sample->data);
  sample->data = NULL;
}

/*** public interface ***/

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
  return sample->source->topic_name;
}

const char *dds_router_sample_type_name (const dds_router_sample_t *sample)
{
  return sample->source->type_name;
}

const char *dds_router_sample_source_domain (const dds_router_sample_t *sample)
{
  return sample->source->domain.name;
}

dds_instance_handle_t dds_router_sample_source_writer (const dds_router_sample_t *sample)
{
  return sample->source->writer;
}

dds_return_t dds_router_sample_instance (const dds_router_sample_t *sample, dds_router_instance_t *instance)
{
  if (dds__router_serdata_identity (sample->serdata) == DDS__ROUTER_IDENTITY_NONE)
    return DDS_RETCODE_NO_DATA;
  const ddsi_keyhash_t *keyhash = dds__router_serdata_keyhash (sample->serdata);
  DDSRT_STATIC_ASSERT (sizeof (instance->value) == sizeof (keyhash->value));
  memcpy (instance->value, keyhash->value, sizeof (instance->value));
  return DDS_RETCODE_OK;
}

dds_router_sample_t *dds_router_sample_copy (const dds_router_sample_t *sample)
{
  struct dds_router_sample *copy = ddsrt_malloc (sizeof (*copy));
  *copy = *sample;
  copy->data = NULL;
  (void) ddsi_serdata_ref (copy->serdata);
  ddsrt_atomic_inc32 (&copy->source->refc);
  return copy;
}

void dds_router_sample_free (dds_router_sample_t *sample)
{
  if (sample == NULL)
    return;
  dds__router_sample_free_data (sample);
  ddsi_serdata_unref (sample->serdata);
  dds__router_source_unref (sample->source);
  ddsrt_free (sample);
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
  dds__router_sample_free_data (sample);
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
  return sample->source->type ? sample->source->type->desc : NULL;
}

static dds_return_t get_type (const struct dds_router_sample *sample, const dds_topic_descriptor_t *desc, const struct dds__router_type **type)
{
  if (desc == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (sample->source->type && sample->source->type->desc == desc)
  {
    *type = sample->source->type;
    return DDS_RETCODE_OK;
  }
  struct dds__router_types *types = sample->types;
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
  /* the type can have a different name if it is specified for the topic in the configuration */
  const char *type_name = sample->source->type ? sample->source->type->desc->m_typename : sample->source->type_name;
  return dds__router_type_matches (*type, type_name, sample->source->type_info) ? DDS_RETCODE_OK : DDS_RETCODE_PRECONDITION_NOT_MET;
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
    dds__router_sample_free_data (sample);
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
