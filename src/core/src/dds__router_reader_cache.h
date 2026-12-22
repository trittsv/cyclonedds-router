// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_READER_CACHE_H
#define DDS__ROUTER_READER_CACHE_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"
#include "dds/ddsc/dds_rhc.h"
#include "dds/ddsi/ddsi_guid.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* Reader history cache that is a queue of everything that happened, for use with
   dds_create_reader_rhc.

   The history cache of an ordinary reader gives the current state of the instances. For forwarding
   data that is not enough: a write following a dispose hides the latter, and a dispose doesn't
   come with the serialized key. Here nothing is combined: each write, dispose and unregister is an
   event of its own, as is losing a writer, and they are in the order in which they were received.

   The regular read and take operations are not supported, instead the events are taken directly
   from the cache. The DATA_AVAILABLE status works as usual, with the exception that only the
   application resets it. So a consumer using a waitset must do this:

     wait; dds_take_status (reader, &status, DDS_DATA_AVAILABLE_STATUS); take until there's nothing

   in this order, or it could miss events. */

enum dds__router_overflow {
  /* Discards the oldest sample. The last operation on each instance is the last to go, which makes
     it the better choice for retaining the correct state of the instances. */
  DDS__ROUTER_OVERFLOW_DROP_OLDEST,
  /* Discards the sample just received */
  DDS__ROUTER_OVERFLOW_DROP_NEWEST
};

struct dds__router_event {
  /* The operation is given by the kind and status info, a write has status info 0. A null pointer
     means the writer is gone or lost its liveliness, which implicitly unregisters all its instances.
     In the latter case there can be more samples of this writer later on. */
  struct ddsi_serdata *serdata;
  ddsi_guid_t writer_guid;
  dds_instance_handle_t writer_handle; /* same as the publication_handle in the sample info */
  bool autodispose; /* whether the writer disposes the instances that it unregisters */
};

struct dds__router_reader_cache_stats {
  uint32_t samples;  /* number of samples currently in the cache */
  uint64_t received; /* total number of samples received, including those dropped or expired */
  uint64_t dropped;  /* discarded because the cache was full */
  uint64_t expired;  /* discarded because the lifespan expired before they were taken */
};

/**
 * @brief Creates a new reader cache
 *
 * It always accepts what Cyclone delivers. Rejecting a sample doesn't result in a well-defined
 * behaviour: depending on the internal path taken Cyclone either blocks the thread that receives
 * the data while retrying forever, or it silently drops the sample.
 *
 * The reader becomes the owner if creating it succeeds, else it must be freed using dds_rhc_free.
 *
 * @param[in] max_samples  maximum number of samples, at least 1. Lost writers don't count and are never discarded.
 * @param[in] overflow     what to do when there are more
 *
 * @returns the reader cache
 */
struct dds_rhc *dds__router_reader_cache_new (uint32_t max_samples, enum dds__router_overflow overflow);

/**
 * @brief Takes the oldest events
 *
 * The cache is freed when the reader is deleted, it is up to the caller to not use it anymore by then.
 *
 * @param[in]  rhc     the reader cache
 * @param[out] events  the events, the caller has to call ddsi_serdata_unref on the serdatas that are not null
 * @param[in]  max     size of events
 *
 * @returns number of events, 0 if there are none
 */
uint32_t dds__router_reader_cache_take (struct dds_rhc *rhc, struct dds__router_event *events, uint32_t max);

/** @brief Gets the statistics */
void dds__router_reader_cache_get_stats (struct dds_rhc *rhc, struct dds__router_reader_cache_stats *stats);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_READER_CACHE_H */
