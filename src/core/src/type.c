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
#include "dds/ddsi/ddsi_sertype.h"
#include "dds/ddsi/ddsi_typewrap.h"
#include "dds/ddsrt/endian.h"
#include "dds/ddsrt/heap.h"

#include "dds__router_type.h"

#define CDR_HEADER_SIZE 4u

/*** types ***/

struct dds__router_type *dds__router_type_new (const dds_topic_descriptor_t *desc)
{
  struct dds__router_type *type = ddsrt_calloc (1, sizeof (*type));
  ddsrt_atomic_st32 (&type->refc, 1);
  type->desc = desc;
  if (dds_cdrstream_desc_from_topic_desc (&type->cdr, desc) != DDS_RETCODE_OK)
  {
    ddsrt_free (type);
    return NULL;
  }
  if (desc->type_information.sz > 0 && desc->type_information.data != NULL)
    type->type_info = ddsi_typeinfo_deser (desc->type_information.data, desc->type_information.sz);
  return type;
}

struct dds__router_type *dds__router_type_ref (struct dds__router_type *type)
{
  ddsrt_atomic_inc32 (&type->refc);
  return type;
}

void dds__router_type_free (struct dds__router_type *type)
{
  if (type == NULL || ddsrt_atomic_dec32_nv (&type->refc) > 0)
    return;
  dds_cdrstream_desc_fini (&type->cdr, &dds_cdrstream_default_allocator);
  if (type->type_info)
    ddsi_typeinfo_free (type->type_info);
  if (type->owned_desc)
    (void) dds_delete_topic_descriptor (type->owned_desc);
  ddsrt_free (type);
}

struct dds__router_type *dds__router_type_lookup (dds_entity_t participant, const ddsi_typeinfo_t *type_info, bool request)
{
  /* Cyclone only sends a request if there is a timeout, so use the shortest possible */
  dds_topic_descriptor_t *desc;
  if (dds_create_topic_descriptor (DDS_FIND_SCOPE_GLOBAL, participant, type_info, request ? 1 : 0, &desc) != DDS_RETCODE_OK)
    return NULL;
  struct dds__router_type *type = dds__router_type_new (desc);
  if (type == NULL)
    (void) dds_delete_topic_descriptor (desc);
  else
    type->owned_desc = desc;
  return type;
}

const ddsi_typeinfo_t *dds__router_get_type_info (const dds_builtintopic_endpoint_t *ep)
{
  const dds_typeinfo_t *type_info = NULL;
  (void) dds_builtintopic_get_endpoint_type_info ((dds_builtintopic_endpoint_t *) ep, &type_info);
  return type_info;
}

bool dds__router_type_info_equal (const ddsi_typeinfo_t *a, const ddsi_typeinfo_t *b)
{
  if (a == NULL || b == NULL)
    return a == b;
  return ddsi_typeinfo_equal (a, b, DDSI_TYPE_IGNORE_DEPS);
}

bool dds__router_type_matches (const struct dds__router_type *type, const char *type_name, const ddsi_typeinfo_t *type_info)
{
  if (type_info == NULL)
    return strcmp (type->desc->m_typename, type_name) == 0;
  if (type->type_info == NULL)
    return false;
  /* The minimal type determines the layout. The complete one also includes names, but there may be
     implementations that only provide that. */
  const ddsi_typeid_t *a = ddsi_typeinfo_minimal_typeid (type->type_info), *b = ddsi_typeinfo_minimal_typeid (type_info);
  if (ddsi_typeid_is_none (a) || ddsi_typeid_is_none (b))
  {
    a = ddsi_typeinfo_complete_typeid (type->type_info);
    b = ddsi_typeinfo_complete_typeid (type_info);
  }
  return !ddsi_typeid_is_none (a) && !ddsi_typeid_is_none (b) && ddsi_typeid_compare (a, b) == 0;
}

/*** serialized data ***/

dds_return_t dds__router_cdr_normalize (const struct dds_cdrstream_desc *desc, enum ddsi_serdata_kind kind, const unsigned char *cdr, uint32_t size, dds_istream_t *is, unsigned char **buffer, uint32_t *actual_size)
{
  uint16_t identifier, options;
  if (size < CDR_HEADER_SIZE)
    return DDS_RETCODE_BAD_PARAMETER;
  memcpy (&identifier, cdr, sizeof (identifier));
  memcpy (&options, cdr + sizeof (identifier), sizeof (options));
  if (!DDSI_RTPS_CDR_ENC_IS_VALID (identifier))
    return DDS_RETCODE_BAD_PARAMETER;
  const bool bswap = !DDSI_RTPS_CDR_ENC_IS_NATIVE (identifier);
  const uint32_t xcdr_version = ddsi_sertype_enc_id_xcdr_version (DDSI_RTPS_CDR_ENC_TO_NATIVE (identifier));
  const uint32_t padding = ddsrt_fromBE2u (options) & DDS_CDR_HDR_PADDING_MASK;
  if (size - CDR_HEADER_SIZE < padding)
    return DDS_RETCODE_BAD_PARAMETER;
  const uint32_t data_size = size - CDR_HEADER_SIZE - padding;

  /* validating the data is required for using the other functions and changes it in place */
  unsigned char *data = ddsrt_malloc (data_size > 0 ? data_size : 1);
  memcpy (data, cdr + CDR_HEADER_SIZE, data_size);
  switch (dds_stream_normalize_to_istream (is, data, data_size, bswap, xcdr_version, desc, kind == SDK_KEY, actual_size))
  {
    case DDS_STREAM_NORMALIZE_SUCCESS:
      *buffer = data;
      return DDS_RETCODE_OK;
    case DDS_STREAM_NORMALIZE_DISCARD:
      ddsrt_free (data);
      return DDS_RETCODE_NO_DATA;
    case DDS_STREAM_NORMALIZE_ERROR:
      break;
  }
  ddsrt_free (data);
  return DDS_RETCODE_BAD_PARAMETER;
}

dds_return_t dds__router_type_read (const struct dds__router_type *type, enum ddsi_serdata_kind kind, const unsigned char *cdr, uint32_t size, void **data)
{
  dds_istream_t is;
  unsigned char *buffer;
  uint32_t actual_size;
  const dds_return_t rc = dds__router_cdr_normalize (&type->cdr, kind, cdr, size, &is, &buffer, &actual_size);
  if (rc != DDS_RETCODE_OK)
    return rc;
  *data = dds_alloc (type->desc->m_size); /* sets it to 0 */
  if (kind == SDK_DATA)
    dds_stream_read_sample (&is, *data, &dds_cdrstream_default_allocator, &type->cdr);
  else if (type->desc->m_nkeys > 0)
    dds_stream_read_key (&is, *data, &dds_cdrstream_default_allocator, &type->cdr);
  ddsrt_free (buffer);
  return DDS_RETCODE_OK;
}

void dds__router_type_free_sample (const struct dds__router_type *type, void *data)
{
  if (data == NULL)
    return;
  dds_stream_free_sample (data, &dds_cdrstream_default_allocator, type->cdr.ops.ops);
  dds_free (data);
}

dds_return_t dds__router_type_write (const struct dds__router_type *type, const unsigned char *original, const void *data, unsigned char **cdr, size_t *size)
{
  uint16_t identifier;
  memcpy (&identifier, original, sizeof (identifier));
  if (!DDSI_RTPS_CDR_ENC_IS_VALID (identifier))
    return DDS_RETCODE_BAD_PARAMETER;
  identifier = DDSI_RTPS_CDR_ENC_TO_NATIVE (identifier);

  dds_ostream_t os;
  dds_ostream_init (&os, &dds_cdrstream_default_allocator, 0, ddsi_sertype_enc_id_xcdr_version (identifier));
  const bool ok = dds_stream_write_sample (&os, &dds_cdrstream_default_allocator, data, &type->cdr);
  if (ok)
  {
    /* the size is a multiple of 4, the header has the number of bytes added for that */
    const uint16_t padding = (uint16_t) ((4 - os.m_index % 4) % 4);
    const uint16_t options = ddsrt_toBE2u (padding);
    *size = CDR_HEADER_SIZE + (size_t) os.m_index + padding;
    *cdr = ddsrt_malloc (*size);
    memcpy (*cdr, &identifier, sizeof (identifier));
    memcpy (*cdr + sizeof (identifier), &options, sizeof (options));
    if (os.m_index > 0)
      memcpy (*cdr + CDR_HEADER_SIZE, os.m_buffer, os.m_index);
    memset (*cdr + CDR_HEADER_SIZE + os.m_index, 0, padding);
  }
  dds_ostream_fini (&os, &dds_cdrstream_default_allocator);
  return ok ? DDS_RETCODE_OK : DDS_RETCODE_BAD_PARAMETER;
}
