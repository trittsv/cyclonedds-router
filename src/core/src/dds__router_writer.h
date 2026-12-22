// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_WRITER_H
#define DDS__ROUTER_WRITER_H

#include <stdbool.h>

#include "dds/dds.h"
#include "dds/ddsi/ddsi_sertype.h"

#include "dds__router_type.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* A writer in the target domain that represents one in the source domain */
struct dds__router_writer {
  dds_entity_t topic; /* a transform can give each writer a different one */
  dds_entity_t writer; /* 0 if there is none */
  const struct ddsi_sertype *sertype; /* owned by topic */
  bool needs_identity; /* only works if the instances are known */
  dds_time_t assert_at; /* DDS_NEVER unless liveliness is manual */
  dds_duration_t assert_interval;
};

struct dds__router_writer_config {
  dds_entity_t target;      /* participant */
  const char *source_topic; /* for messages */
  const char *topic_name;
  const char *type_name;
  bool has_key;
  const struct dds__router_type *type; /* NULL if unknown */
  bool no_keyhash;          /* see dds__router_bridge_config */
  bool has_identity;        /* whether the instances are known */
  dds_qos_t *qos;           /* may be changed */
};

/** @brief Creates a topic with an opaque sertype */
dds_entity_t dds__router_create_topic (dds_entity_t participant, const char *name, const char *type_name, bool has_key, const struct dds__router_type *type, bool no_keyhash, const struct ddsi_sertype **sertype);

/** @brief Initializes it without a writer */
void dds__router_writer_init (struct dds__router_writer *w);

/**
 * @brief Creates the writer
 *
 * @returns DDS_RETCODE_OK, DDS_RETCODE_PRECONDITION_NOT_MET if the QoS requires the instances to be
 *          known, or any other error. The reason is logged.
 */
dds_return_t dds__router_writer_create (struct dds__router_writer *w, const struct dds__router_writer_config *config);

/**
 * @brief Deletes the writer if there is one
 *
 * If there is reliable data that readers have yet to acknowledge this blocks for at most Cyclone's
 * linger duration. That includes readers that haven't discovered the writer yet, so data isn't lost
 * if a source writer exists only for a moment.
 */
void dds__router_writer_delete (struct dds__router_writer *w);

/** @brief Writes a sample, returns DDS_RETCODE_NO_DATA if there is only a key hash that can't be converted to a key */
dds_return_t dds__router_writer_write (const struct dds__router_writer *w, const struct ddsi_serdata *serdata);

/** @brief Asserts the liveliness if it is time to do so and returns when to call it again */
dds_time_t dds__router_writer_assert_liveliness (struct dds__router_writer *w, dds_time_t tnow);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_WRITER_H */
