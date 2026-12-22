// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "dds/cdr/dds_cdrstream.h"
#include "dds/ddsi/ddsi_keyhash.h"
#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsi/ddsi_radmin.h"
#include "dds/ddsrt/atomics.h"
#include "dds/ddsrt/endian.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/md5.h"
#include "dds/ddsrt/mh3.h"
#include "dds/ddsrt/static_assert.h"

#include "dds__router_sertype.h"

#define CDR_HEADER_SIZE 4u

struct opaque_sertype {
  struct ddsi_sertype c;
  bool has_desc;
  struct dds_cdrstream_desc desc;
};

/* Serialized data including the encoding header, immutable and shared by all serdatas that were
   created from the same sample */
struct payload {
  ddsrt_atomic_uint32_t refc;
  uint32_t size;
  unsigned char data[];
};

struct opaque_serdata {
  struct ddsi_serdata c;
  enum dds__router_identity identity;
  ddsi_keyhash_t keyhash; /* unique number if identity = NONE, 0 if KEYLESS */
  struct payload *payload; /* NULL if only the key hash is known */
};

enum convert_result {
  CONVERT_OK,
  CONVERT_DISCARD,
  CONVERT_ERROR
};

static const struct ddsi_sertype_ops opaque_sertype_ops;
static const struct ddsi_serdata_ops opaque_serdata_ops;

/*** payload ***/

static struct payload *payload_new (size_t size)
{
  /* Cyclone reads up to the next multiple of 4 */
  if (size < CDR_HEADER_SIZE || size > UINT32_MAX - 3)
    return NULL;
  const size_t aligned_size = (size + 3) & ~(size_t) 3;
  struct payload *p = ddsrt_malloc_s (sizeof (*p) + aligned_size);
  if (p == NULL)
    return NULL;
  ddsrt_atomic_st32 (&p->refc, 1);
  p->size = (uint32_t) size;
  memset (p->data + size, 0, aligned_size - size);
  return p;
}

static struct payload *payload_ref (struct payload *p)
{
  ddsrt_atomic_inc32 (&p->refc);
  return p;
}

static void payload_unref (struct payload *p)
{
  if (p && ddsrt_atomic_dec32_ov (&p->refc) == 1)
    ddsrt_free (p);
}

/*** key hash ***/

static bool keyhash_is_key (const struct dds_cdrstream_desc *desc, uint32_t xcdr_version)
{
  /* depends on the worst-case size, not on the actual one (XTypes 7.6.8) */
  return desc->flagset & (xcdr_version == DDSI_RTPS_CDR_ENC_VERSION_1 ? DDS_TOPIC_FIXED_KEY : DDS_TOPIC_FIXED_KEY_XCDR2_KEYHASH);
}

/* Calculates the key hash in the same way as Cyclone does for its own types. On success
   actual_size is set to the size of the data that was used, excluding the header. */
static enum convert_result calc_keyhash (const struct dds_cdrstream_desc *desc, enum ddsi_serdata_kind kind, const struct payload *p, ddsi_keyhash_t *keyhash, uint32_t *actual_size)
{
  uint16_t identifier, options;
  memcpy (&identifier, p->data, sizeof (identifier));
  memcpy (&options, p->data + sizeof (identifier), sizeof (options));
  if (!DDSI_RTPS_CDR_ENC_IS_VALID (identifier))
    return CONVERT_ERROR;
  const bool bswap = !DDSI_RTPS_CDR_ENC_IS_NATIVE (identifier);
  const uint32_t xcdr_version = ddsi_sertype_enc_id_xcdr_version (DDSI_RTPS_CDR_ENC_TO_NATIVE (identifier));
  const uint32_t padding = ddsrt_fromBE2u (options) & DDS_CDR_HDR_PADDING_MASK;
  if (p->size - CDR_HEADER_SIZE < padding)
    return CONVERT_ERROR;
  const uint32_t size = p->size - CDR_HEADER_SIZE - padding;

  /* validating the data is required for using the other functions and changes it in place */
  unsigned char *data = ddsrt_malloc (size > 0 ? size : 1);
  memcpy (data, p->data + CDR_HEADER_SIZE, size);
  dds_istream_t is;
  switch (dds_stream_normalize_to_istream (&is, data, size, bswap, xcdr_version, desc, kind == SDK_KEY, actual_size))
  {
    case DDS_STREAM_NORMALIZE_SUCCESS:
      break;
    case DDS_STREAM_NORMALIZE_DISCARD:
      ddsrt_free (data);
      return CONVERT_DISCARD;
    case DDS_STREAM_NORMALIZE_ERROR:
      ddsrt_free (data);
      return CONVERT_ERROR;
  }

  enum convert_result result = CONVERT_ERROR;
  dds_ostream_t key;
  dds_ostreamBE_t keyBE;
  dds_ostream_init (&key, &dds_cdrstream_default_allocator, 0, DDSI_RTPS_CDR_ENC_VERSION_2);
  dds_ostreamBE_init (&keyBE, &dds_cdrstream_default_allocator, 0, xcdr_version);
  bool ok = true;
  if (kind == SDK_DATA)
    ok = dds_stream_extract_key_from_data (&is, &key, &dds_cdrstream_default_allocator, desc);
  else if (xcdr_version == DDSI_RTPS_CDR_ENC_VERSION_1)
    dds_stream_extract_key_from_key (&is, &key, DDS_CDR_KEY_SERIALIZATION_SAMPLE, &dds_cdrstream_default_allocator, desc);
  if (ok)
  {
    if (kind == SDK_DATA || xcdr_version == DDSI_RTPS_CDR_ENC_VERSION_1)
      dds_istream_init_well_formed (&is, key.m_index, key.m_buffer, DDSI_RTPS_CDR_ENC_VERSION_2);
    dds_stream_extract_keyBE_from_key (&is, &keyBE, DDS_CDR_KEY_SERIALIZATION_KEYHASH, &dds_cdrstream_default_allocator, desc);
    if (!keyhash_is_key (desc, xcdr_version))
    {
      ddsrt_md5_state_t md5st;
      ddsrt_md5_init (&md5st);
      ddsrt_md5_append (&md5st, keyBE.x.m_buffer, keyBE.x.m_index);
      ddsrt_md5_finish (&md5st, keyhash->value);
      result = CONVERT_OK;
    }
    else if (keyBE.x.m_index <= sizeof (keyhash->value))
    {
      memset (keyhash->value, 0, sizeof (keyhash->value));
      memcpy (keyhash->value, keyBE.x.m_buffer, keyBE.x.m_index);
      result = CONVERT_OK;
    }
  }
  dds_ostreamBE_fini (&keyBE, &dds_cdrstream_default_allocator);
  dds_ostream_fini (&key, &dds_cdrstream_default_allocator);
  ddsrt_free (data);
  return result;
}

/*** serdata ***/

/* Takes over the reference to the payload */
static struct opaque_serdata *serdata_new (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, enum dds__router_identity identity, const ddsi_keyhash_t *keyhash, struct payload *payload)
{
  struct opaque_serdata *d = ddsrt_malloc (sizeof (*d));
  ddsi_serdata_init (&d->c, type, kind);
  d->identity = identity;
  d->payload = payload;
  if (keyhash)
    d->keyhash = *keyhash;
  else
    memset (&d->keyhash, 0, sizeof (d->keyhash));
  d->c.hash = ddsrt_mh3 (&d->keyhash, sizeof (d->keyhash), type->serdata_basehash);
  return d;
}

static struct ddsi_serdata *serdata_new_unidentified (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, struct payload *payload)
{
  static ddsrt_atomic_uint64_t last_id = DDSRT_ATOMIC_UINT64_INIT (0);
  const uint64_t id = ddsrt_atomic_inc64_nv (&last_id);
  ddsi_keyhash_t keyhash;
  memset (&keyhash, 0, sizeof (keyhash));
  memcpy (keyhash.value, &id, sizeof (id));
  return &serdata_new (type, kind, DDS__ROUTER_IDENTITY_NONE, &keyhash, payload)->c;
}

/* Takes over the reference to the payload */
static struct ddsi_serdata *serdata_from_payload (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, const ddsi_keyhash_t *keyhash, struct payload *payload)
{
  const struct opaque_sertype *tp = (const struct opaque_sertype *) type;
  if (!type->has_key)
    return &serdata_new (type, kind, DDS__ROUTER_IDENTITY_KEYLESS, NULL, payload)->c;
  if (keyhash)
    return &serdata_new (type, kind, DDS__ROUTER_IDENTITY_KEYHASH, keyhash, payload)->c;
  if (!tp->has_desc)
    return serdata_new_unidentified (type, kind, payload);

  ddsi_keyhash_t calculated;
  uint32_t actual_size;
  switch (calc_keyhash (&tp->desc, kind, payload, &calculated, &actual_size))
  {
    case CONVERT_OK:
      return &serdata_new (type, kind, DDS__ROUTER_IDENTITY_KEYHASH, &calculated, payload)->c;
    case CONVERT_DISCARD:
      payload_unref (payload);
      return DDSI_SERDATA_FROM_SER_DISCARD;
    case CONVERT_ERROR:
      break;
  }
  payload_unref (payload);
  return NULL;
}

static uint32_t serdata_get_size (const struct ddsi_serdata *dcmn)
{
  const struct opaque_serdata *d = (const struct opaque_serdata *) dcmn;
  return d->payload ? d->payload->size : 0;
}

static bool serdata_eqkey (const struct ddsi_serdata *acmn, const struct ddsi_serdata *bcmn)
{
  const struct opaque_serdata *a = (const struct opaque_serdata *) acmn;
  const struct opaque_serdata *b = (const struct opaque_serdata *) bcmn;
  return a->identity == b->identity && memcmp (&a->keyhash, &b->keyhash, sizeof (a->keyhash)) == 0;
}

static void serdata_free (struct ddsi_serdata *dcmn)
{
  struct opaque_serdata *d = (struct opaque_serdata *) dcmn;
  payload_unref (d->payload);
  ddsrt_free (d);
}

static struct ddsi_serdata *serdata_from_ser (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, const struct ddsi_rdata *fragchain, size_t size)
{
  struct payload *payload = payload_new (size);
  if (payload == NULL)
    return NULL;
  uint32_t off = 0;
  for (const struct ddsi_rdata *frag = fragchain; frag != NULL; frag = frag->nextfrag)
  {
    /* fragments are in order and complete but may overlap */
    assert (frag->min <= off && frag->maxp1 <= size);
    if (frag->maxp1 > off)
    {
      const unsigned char *src = DDSI_RMSG_PAYLOADOFF (frag->rmsg, DDSI_RDATA_PAYLOAD_OFF (frag));
      memcpy (payload->data + off, src + off - frag->min, frag->maxp1 - off);
      off = frag->maxp1;
    }
  }
  assert (off == size);
  /* What ddsi_serdata_keyhash_from_fragchain does, but that isn't exported */
  const ddsi_keyhash_t *keyhash = NULL;
  if (fragchain->keyhash_zoff != 0)
    keyhash = (const ddsi_keyhash_t *) DDSI_RMSG_PAYLOADOFF (fragchain->rmsg, DDSI_RDATA_KEYHASH_OFF (fragchain));
  return serdata_from_payload (type, kind, keyhash, payload);
}

static struct ddsi_serdata *serdata_from_ser_iov (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, ddsrt_msg_iovlen_t niov, const ddsrt_iovec_t *iov, size_t size)
{
  struct payload *payload = payload_new (size);
  if (payload == NULL)
    return NULL;
  size_t off = 0;
  for (ddsrt_msg_iovlen_t i = 0; i < niov && off < size; i++)
  {
    /* the last one may include padding */
    const size_t n = (iov[i].iov_len <= size - off) ? iov[i].iov_len : size - off;
    memcpy (payload->data + off, iov[i].iov_base, n);
    off += n;
  }
  assert (off == size);
  return serdata_from_payload (type, kind, NULL, payload);
}

static struct ddsi_serdata *serdata_from_keyhash (const struct ddsi_sertype *type, const struct ddsi_keyhash *keyhash)
{
  const struct opaque_sertype *tp = (const struct opaque_sertype *) type;
  if (!type->has_key)
  {
    struct payload *payload = payload_new (CDR_HEADER_SIZE);
    if (payload == NULL)
      return NULL;
    memset (payload->data, 0, CDR_HEADER_SIZE);
    return serdata_from_payload (type, SDK_KEY, NULL, payload);
  }

  /* The key hash of a small key is the big-endian serialized key followed by zeros */
  struct payload *payload = NULL;
  if (tp->has_desc && keyhash_is_key (&tp->desc, DDSI_RTPS_CDR_ENC_VERSION_2))
  {
    if ((payload = payload_new (CDR_HEADER_SIZE + sizeof (*keyhash))) == NULL)
      return NULL;
    memset (payload->data, 0, CDR_HEADER_SIZE); /* big-endian XCDR1 */
    memcpy (payload->data + CDR_HEADER_SIZE, keyhash, sizeof (*keyhash));
    ddsi_keyhash_t calculated;
    uint32_t actual_size;
    if (calc_keyhash (&tp->desc, SDK_KEY, payload, &calculated, &actual_size) != CONVERT_OK)
    {
      payload_unref (payload);
      return NULL;
    }
    /* The remainder consists of zeros, so it is already in the form that payload_new requires */
    payload->size = CDR_HEADER_SIZE + actual_size;
  }
  return &serdata_new (type, SDK_KEY, DDS__ROUTER_IDENTITY_KEYHASH, keyhash, payload)->c;
}

static struct ddsi_serdata *serdata_from_sample (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, const void *sample)
{
  (void) type; (void) kind; (void) sample;
  return NULL;
}

static void serdata_to_ser (const struct ddsi_serdata *dcmn, size_t off, size_t sz, void *buf)
{
  const struct opaque_serdata *d = (const struct opaque_serdata *) dcmn;
  memcpy (buf, d->payload->data + off, sz);
}

static struct ddsi_serdata *serdata_to_ser_ref (const struct ddsi_serdata *dcmn, size_t off, size_t sz, ddsrt_iovec_t *ref)
{
  const struct opaque_serdata *d = (const struct opaque_serdata *) dcmn;
  ref->iov_base = d->payload->data + off;
  ref->iov_len = (ddsrt_iov_len_t) sz;
  return ddsi_serdata_ref (dcmn);
}

static void serdata_to_ser_unref (struct ddsi_serdata *dcmn, const ddsrt_iovec_t *ref)
{
  (void) ref;
  ddsi_serdata_unref (dcmn);
}

static bool serdata_to_sample (const struct ddsi_serdata *dcmn, void *sample, void **bufptr, void *buflim)
{
  (void) dcmn; (void) sample; (void) bufptr; (void) buflim;
  return false;
}

static struct ddsi_serdata *serdata_to_untyped (const struct ddsi_serdata *dcmn)
{
  /* Used as key in the administration of instances: doesn't keep the payload alive */
  const struct opaque_serdata *d = (const struct opaque_serdata *) dcmn;
  struct opaque_serdata *u = serdata_new (d->c.type, SDK_KEY, d->identity, &d->keyhash, NULL);
  u->c.type = NULL;
  return &u->c;
}

static bool serdata_untyped_to_sample (const struct ddsi_sertype *type, const struct ddsi_serdata *dcmn, void *sample, void **bufptr, void *buflim)
{
  (void) type; (void) dcmn; (void) sample; (void) bufptr; (void) buflim;
  return false;
}

static size_t serdata_print (const struct ddsi_sertype *type, const struct ddsi_serdata *dcmn, char *buf, size_t size)
{
  (void) type;
  const int n = snprintf (buf, size, "(opaque, %"PRIu32" bytes)", serdata_get_size (dcmn));
  return n < 0 ? 0 : (size_t) n;
}

static void serdata_get_keyhash (const struct ddsi_serdata *dcmn, struct ddsi_keyhash *buf, bool force_md5)
{
  /* There is no way of not returning a key hash. A receiver that relies on one that is a unique
     number is no worse off than the router. */
  const struct opaque_serdata *d = (const struct opaque_serdata *) dcmn;
  if (!force_md5)
    *buf = d->keyhash;
  else
  {
    /* This is for hiding the key if DDS Security is used for encrypting the data. The result is
       not the one specified, because whether it already is a hash and else the size of the key are
       not known, but it does identify the instance. */
    ddsrt_md5_state_t md5st;
    ddsrt_md5_init (&md5st);
    ddsrt_md5_append (&md5st, d->keyhash.value, sizeof (d->keyhash.value));
    ddsrt_md5_finish (&md5st, buf->value);
  }
}

static struct ddsi_serdata *serdata_from_loaned_sample (const struct ddsi_sertype *type, enum ddsi_serdata_kind kind, const char *sample, struct dds_loaned_sample *loaned_sample, bool will_require_cdr)
{
  (void) type; (void) kind; (void) sample; (void) loaned_sample; (void) will_require_cdr;
  return NULL;
}

static struct ddsi_serdata *serdata_from_psmx (const struct ddsi_sertype *type, struct dds_loaned_sample *loaned_sample)
{
  (void) type; (void) loaned_sample;
  return NULL;
}

static const struct ddsi_serdata_ops opaque_serdata_ops = {
  .eqkey = serdata_eqkey,
  .get_size = serdata_get_size,
  .from_ser = serdata_from_ser,
  .from_ser_iov = serdata_from_ser_iov,
  .from_keyhash = serdata_from_keyhash,
  .from_sample = serdata_from_sample,
  .to_ser = serdata_to_ser,
  .to_ser_ref = serdata_to_ser_ref,
  .to_ser_unref = serdata_to_ser_unref,
  .to_sample = serdata_to_sample,
  .to_untyped = serdata_to_untyped,
  .untyped_to_sample = serdata_untyped_to_sample,
  .free = serdata_free,
  .print = serdata_print,
  .get_keyhash = serdata_get_keyhash,
  .from_loaned_sample = serdata_from_loaned_sample,
  .from_psmx = serdata_from_psmx
};

/*** sertype ***/

static void sertype_free (struct ddsi_sertype *tpcmn)
{
  struct opaque_sertype *tp = (struct opaque_sertype *) tpcmn;
  if (tp->has_desc)
    dds_cdrstream_desc_fini (&tp->desc, &dds_cdrstream_default_allocator);
  ddsi_sertype_fini (&tp->c);
  ddsrt_free (tp);
}

static bool sertype_equal (const struct ddsi_sertype *acmn, const struct ddsi_sertype *bcmn)
{
  const struct opaque_sertype *a = (const struct opaque_sertype *) acmn;
  const struct opaque_sertype *b = (const struct opaque_sertype *) bcmn;
  if (a->has_desc != b->has_desc || a->c.request_keyhash != b->c.request_keyhash)
    return false;
  if (!a->has_desc)
    return true;
  if (a->desc.flagset != b->desc.flagset || a->desc.keys.nkeys != b->desc.keys.nkeys || a->desc.ops.nops != b->desc.ops.nops)
    return false;
  for (uint32_t i = 0; i < a->desc.keys.nkeys; i++)
    if (a->desc.keys.keys[i].ops_offs != b->desc.keys.keys[i].ops_offs || a->desc.keys.keys[i].idx != b->desc.keys.keys[i].idx)
      return false;
  return memcmp (a->desc.ops.ops, b->desc.ops.ops, a->desc.ops.nops * sizeof (*a->desc.ops.ops)) == 0;
}

static uint32_t sertype_hash (const struct ddsi_sertype *tpcmn)
{
  const struct opaque_sertype *tp = (const struct opaque_sertype *) tpcmn;
  if (!tp->has_desc)
    return 0;
  return ddsrt_mh3 (tp->desc.ops.ops, tp->desc.ops.nops * sizeof (*tp->desc.ops.ops), tp->desc.flagset);
}

/* Cyclone requires these for managing arrays of samples, even if these never contain any data */

static void sertype_zero_samples (const struct ddsi_sertype *tp, void *samples, size_t count)
{
  (void) tp; (void) samples; (void) count;
}

static void sertype_realloc_samples (void **ptrs, const struct ddsi_sertype *tp, void *old, size_t oldcount, size_t count)
{
  (void) tp; (void) oldcount;
  char *new = ddsrt_realloc (old, count > 0 ? count : 1);
  for (size_t i = 0; i < count; i++)
    ptrs[i] = new + i;
}

static void sertype_free_samples (const struct ddsi_sertype *tp, void **ptrs, size_t count, dds_free_op_t op)
{
  (void) tp;
  if (count > 0 && (op & DDS_FREE_ALL_BIT))
    ddsrt_free (ptrs[0]);
}

static dds_return_t sertype_get_serialized_size (const struct ddsi_sertype *tp, enum ddsi_serdata_kind kind, const void *sample, size_t *size, uint16_t *enc_identifier)
{
  (void) tp; (void) kind; (void) sample; (void) size; (void) enc_identifier;
  return DDS_RETCODE_UNSUPPORTED;
}

static bool sertype_serialize_into (const struct ddsi_sertype *tp, enum ddsi_serdata_kind kind, const void *sample, void *dst_buffer, size_t dst_size)
{
  (void) tp; (void) kind; (void) sample; (void) dst_buffer; (void) dst_size;
  return false;
}

static const struct ddsi_sertype_ops opaque_sertype_ops = {
  .version = ddsi_sertype_v0,
  .arg = NULL,
  .free = sertype_free,
  .zero_samples = sertype_zero_samples,
  .realloc_samples = sertype_realloc_samples,
  .free_samples = sertype_free_samples,
  .equal = sertype_equal,
  .hash = sertype_hash,
  .type_id = NULL,
  .type_map = NULL,
  .type_info = NULL,
  .derive_sertype = NULL,
  .get_serialized_size = sertype_get_serialized_size,
  .serialize_into = sertype_serialize_into
};

/*** interface ***/

struct ddsi_sertype *dds__router_sertype_new (const char *type_name, bool has_key, const dds_topic_descriptor_t *desc)
{
  if (desc && (desc->m_nkeys > 0) != has_key)
    return NULL;
  struct opaque_sertype *tp = ddsrt_calloc (1, sizeof (*tp));
  /* without a key there is no use for the descriptor */
  if (desc && has_key)
  {
    if (dds_cdrstream_desc_from_topic_desc (&tp->desc, desc) != DDS_RETCODE_OK)
    {
      ddsrt_free (tp);
      return NULL;
    }
    tp->has_desc = true;
  }
  ddsi_sertype_init_props (&tp->c, type_name, &opaque_sertype_ops, &opaque_serdata_ops, 0,
    has_key ? DDS_DATA_TYPE_CONTAINS_KEY : 0,
    DDS_DATA_REPRESENTATION_FLAG_XCDR1 | DDS_DATA_REPRESENTATION_FLAG_XCDR2,
    has_key ? DDSI_SERTYPE_FLAG_REQUEST_KEYHASH : 0);
  return &tp->c;
}

bool dds__router_sertype_is_opaque (const struct ddsi_sertype *sertype)
{
  return sertype->ops == &opaque_sertype_ops;
}

enum dds__router_identity dds__router_serdata_identity (const struct ddsi_serdata *serdata)
{
  assert (serdata->ops == &opaque_serdata_ops);
  return ((const struct opaque_serdata *) serdata)->identity;
}

bool dds__router_serdata_has_payload (const struct ddsi_serdata *serdata)
{
  assert (serdata->ops == &opaque_serdata_ops);
  return ((const struct opaque_serdata *) serdata)->payload != NULL;
}

/* Takes over the reference to the payload */
static struct ddsi_serdata *serdata_derive (const struct ddsi_sertype *sertype, const struct opaque_serdata *src, struct payload *payload)
{
  struct opaque_serdata *dst = serdata_new (sertype, src->c.kind, src->identity, &src->keyhash, payload);
  dst->c.statusinfo = src->c.statusinfo;
  dst->c.timestamp = src->c.timestamp;
  return &dst->c;
}

struct ddsi_serdata *dds__router_serdata_convert (const struct ddsi_sertype *sertype, const struct ddsi_serdata *serdata)
{
  const struct opaque_serdata *src = (const struct opaque_serdata *) serdata;
  assert (dds__router_sertype_is_opaque (sertype) && serdata->ops == &opaque_serdata_ops);
  assert (sertype->has_key == (src->identity != DDS__ROUTER_IDENTITY_KEYLESS));
  if (src->payload == NULL)
    return NULL;
  return serdata_derive (sertype, src, payload_ref (src->payload));
}

const void *dds__router_serdata_payload (const struct ddsi_serdata *serdata, size_t *size)
{
  assert (dds__router_serdata_has_payload (serdata));
  const struct payload *payload = ((const struct opaque_serdata *) serdata)->payload;
  *size = payload->size;
  return payload->data;
}

struct ddsi_serdata *dds__router_serdata_with_payload (const struct ddsi_serdata *serdata, const void *data, size_t size)
{
  assert (serdata->ops == &opaque_serdata_ops);
  struct payload *payload = payload_new (size);
  if (payload == NULL)
    return NULL;
  memcpy (payload->data, data, size);
  return serdata_derive (serdata->type, (const struct opaque_serdata *) serdata, payload);
}
