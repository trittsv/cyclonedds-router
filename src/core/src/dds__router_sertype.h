// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_SERTYPE_H
#define DDS__ROUTER_SERTYPE_H

#include <stdbool.h>

#include "dds/dds.h"
#include "dds/cdr/dds_cdrstream.h"
#include "dds/ddsi/ddsi_keyhash.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsi/ddsi_sertype.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* The opaque sertype passes on the serialized data exactly as it was received, including the
   encoding header, without knowing anything about the type.

   Cyclone looks up the instance for each sample it receives or writes, before the reader history
   cache gets to see it. So there must be some notion of identity even if the key is unknown. In
   order of preference:

   - the key hash that came with the data. Readers request it, which causes remote Cyclone writers
     to include it, and some other implementations always do.
   - the key hash calculated from the data, if a topic descriptor is available.
   - a unique number, making each sample an instance of its own. It is only good for satisfying
     Cyclone: it never treats different instances as one, but it doesn't recognize that two samples
     are for the same instance either. Anything that depends on instances doesn't work, including
     a keep-last history.

   Samples can't be converted to or from their in-memory representation, so only operations that
   deal with serialized data can be used on readers and writers: dds_takecdr, dds_forwardcdr. PSMX
   is not supported. */

enum dds__router_identity {
  DDS__ROUTER_IDENTITY_NONE,    /* key unknown, each sample is treated as an instance */
  DDS__ROUTER_IDENTITY_KEYLESS, /* topic has no key, there is one instance */
  DDS__ROUTER_IDENTITY_KEYHASH  /* instance is identified by the key hash */
};

/**
 * @brief Creates a new opaque sertype, for use with dds_create_topic_sertype
 *
 * @param[in] type_name  name of the type, needs to be equal to that of the other endpoints for these to match
 * @param[in] has_key    whether the topic has a key
 * @param[in] desc       topic descriptor for determining the key, NULL if unknown. No reference to it is kept.
 *
 * @returns the sertype, or NULL if has_key contradicts the descriptor or the descriptor is invalid
 */
struct ddsi_sertype *dds__router_sertype_new (const char *type_name, bool has_key, const dds_topic_descriptor_t *desc);

/** @brief Returns whether a sertype is an opaque sertype */
bool dds__router_sertype_is_opaque (const struct ddsi_sertype *sertype);

/** @brief Returns how the instance of a sample is identified */
enum dds__router_identity dds__router_serdata_identity (const struct ddsi_serdata *serdata);

/** @brief Returns the key hash: 0 if the topic has no key, not meaningful if the instance isn't identified */
const ddsi_keyhash_t *dds__router_serdata_keyhash (const struct ddsi_serdata *serdata);

/**
 * @brief Returns whether there is data that can be forwarded
 *
 * This is not the case for a dispose/unregister that came with only a key hash if that can't be
 * converted to a key, either because the type is unknown or because it is an MD5 hash.
 */
bool dds__router_serdata_has_payload (const struct ddsi_serdata *serdata);

/**
 * @brief Creates a serdata for writing a sample to a different topic, possibly in another domain
 *
 * The status info, source timestamp and instance identity are retained. Without this conversion
 * Cyclone would convert it itself, which loses the key hash.
 *
 * The payload is shared, not copied.
 *
 * @param[in] sertype  opaque sertype of the writer, must agree with that of serdata on having a key
 * @param[in] serdata  sample with an opaque sertype
 *
 * @returns a new serdata, or NULL if there is no payload
 */
struct ddsi_serdata *dds__router_serdata_convert (const struct ddsi_sertype *sertype, const struct ddsi_serdata *serdata);

/** @brief Returns the serialized data including the header, there must be a payload */
const void *dds__router_serdata_payload (const struct ddsi_serdata *serdata, size_t *size);

/**
 * @brief Creates a serdata that only differs in the payload
 *
 * @param[in] serdata  sample with an opaque sertype
 * @param[in] data     serialized data including the header, with the same key
 * @param[in] size     size of the data
 *
 * @returns a new serdata, or NULL if the size is invalid
 */
struct ddsi_serdata *dds__router_serdata_with_payload (const struct ddsi_serdata *serdata, const void *data, size_t size);

/** @brief Returns whether two samples have the same key, both must have a payload that is valid for the type */
bool dds__router_serdata_equal_key (const struct dds_cdrstream_desc *desc, const struct ddsi_serdata *a, const struct ddsi_serdata *b);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_SERTYPE_H */
