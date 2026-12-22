// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_BRIDGE_H
#define DDS__ROUTER_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#include "dds/dds.h"

#include "dds__router_pipeline.h"
#include "dds__router_reader_cache.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* Forwards a topic from one domain to another, for a group of writers.

   Each writer in the source domain is represented by a writer of its own in the target domain, its
   mirror. Unless changed by a transform this has the same QoS. It exists for as long as the source writer does, hence everything
   that depends on the writer (ownership, liveliness, registrations of instances, partitions) works
   in the target domain without the router having to know about it.

   A bridge doesn't do anything by itself, it is up to the edge to call it when there is something to
   do. Except for getting the statistics all calls must be made by a single thread. */
struct dds__router_bridge;

/* A single reader is sufficient for all writers of a topic for which these are the same. It can
   match other writers as well, because a best-effort reader matches a reliable writer. The bridge
   ignores those: they belong to another one. */
struct dds__router_writer_group {
  char *topic_name;
  char *type_name;
  bool has_key;
  bool reliable;
  bool transient_local; /* or higher */
  bool exclusive;       /* ownership */
  /* Whether the type is needed: because of a transform or sink, or for identifying the instances if there is no
     key hash. The latter only matters for transient-local writers, see dds__router_writer_create. */
  bool typed;
  ddsi_typeinfo_t *type_info; /* NULL if not typed, or if the writer doesn't provide it */
};

/* Receives the data instead of it being written to the target domain. Both functions are called by the
   thread that calls the functions of the bridge. */
struct dds__router_sink {
  void *arg;
  void (*sample) (void *arg, struct dds_router_sample *sample);
  /* The source writer is gone or lost its liveliness. In the latter case there may be more data later
     on, but it then is a new source. Only called if there could have been samples. */
  void (*source_lost) (void *arg, struct dds__router_source *source);
};

struct dds__router_bridge_config {
  dds_entity_t source;       /* participant */
  dds_entity_t target;       /* participant, unused if there is a sink */
  struct dds__router_domain_info source_domain; /* the name must remain valid */
  dds_entity_t publications; /* reader for DCPSPublication in the source domain */
  const struct dds__router_writer_group *group;
  const struct dds__router_pipeline *pipeline; /* NULL if there are no transforms */
  const struct dds__router_sink *sink; /* NULL for writing the data to the target */
  bool needs_type;           /* whether the pipeline or sink needs to know the type */
  struct dds__router_type *type; /* NULL if unknown. On success the bridge becomes the owner. */
  bool no_keyhash;           /* don't ask for the key hash, for testing what happens if a source doesn't provide it */
  uint32_t max_samples;      /* size of the reader cache */
  enum dds__router_overflow overflow;
};

struct dds__router_bridge_stats {
  struct dds__router_reader_cache_stats input;
  uint32_t mirrors;      /* current number of mirrors, or of sources if there is a sink */
  uint64_t forwarded;    /* number of samples written, or passed on to the sink */
  /* Samples not forwarded: */
  uint64_t ignored;      /* writer belongs to another bridge */
  uint64_t filtered;     /* by a transform */
  uint64_t no_mirror;    /* creating the mirror failed */
  uint64_t no_identity;  /* instance unknown, but the QoS of the writer requires it */
  uint64_t no_payload;   /* only a key hash that can't be converted to a key */
  uint64_t write_failed; /* writing failed, e.g. a timeout */
};

/** @brief Gets the group for a writer, needs_type is whether a transform or sink needs the type. Free it with dds__router_writer_group_fini */
void dds__router_writer_group_init (struct dds__router_writer_group *group, const dds_builtintopic_endpoint_t *writer, bool needs_type);

/** @brief Frees the contents of the group */
void dds__router_writer_group_fini (struct dds__router_writer_group *group);

/** @brief Returns whether two groups are the same */
bool dds__router_writer_group_equal (const struct dds__router_writer_group *a, const struct dds__router_writer_group *b);

/**
 * @brief Gets the endpoint data of a writer
 *
 * Cyclone writes it to DCPSPublication before matching the writer with any reader. So once there is
 * data it is available from there, and because of the instance still having a sample it remains so
 * after the writer is gone, until it is taken.
 *
 * @param[in] publications  reader for DCPSPublication
 * @param[in] writer        instance handle of the writer
 *
 * @returns the endpoint, to be freed with dds_builtintopic_free_endpoint, or NULL if unknown
 */
dds_builtintopic_endpoint_t *dds__router_get_publication (dds_entity_t publications, dds_instance_handle_t writer);

/** @brief Creates a bridge */
dds_return_t dds__router_bridge_new (struct dds__router_bridge **bridge, const struct dds__router_bridge_config *config);

/** @brief Frees the bridge */
void dds__router_bridge_free (struct dds__router_bridge *bridge);

/** @brief Returns the group of writers that it is for */
const struct dds__router_writer_group *dds__router_bridge_group (const struct dds__router_bridge *bridge);

/** @brief Returns the reader, for waiting for the DATA_AVAILABLE and SUBSCRIPTION_MATCHED statuses */
dds_entity_t dds__router_bridge_reader (const struct dds__router_bridge *bridge);

/** @brief Determines the matching source writers and creates mirrors for the new ones */
void dds__router_bridge_update_matched (struct dds__router_bridge *bridge);

/** @brief Returns whether the source writer matched at the time of the last dds__router_bridge_update_matched */
bool dds__router_bridge_is_matched (const struct dds__router_bridge *bridge, dds_instance_handle_t writer);

/**
 * @brief Forwards what is in the reader cache
 *
 * @returns whether there is nothing left. If not the function must be called again, it limits how long
 *          it takes if data keeps coming in.
 */
bool dds__router_bridge_forward (struct dds__router_bridge *bridge);

/**
 * @brief Forgets source writers that are gone
 *
 * To be called only if everything received before dds__router_bridge_update_matched has been forwarded.
 *
 * @returns whether there are no source writers left
 */
bool dds__router_bridge_cleanup (struct dds__router_bridge *bridge);

/** @brief Does what needs to be done at certain times and returns when to do so again */
dds_time_t dds__router_bridge_handle_timers (struct dds__router_bridge *bridge, dds_time_t tnow);

/** @brief Gets the statistics */
void dds__router_bridge_get_stats (struct dds__router_bridge *bridge, struct dds__router_bridge_stats *stats);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_BRIDGE_H */
