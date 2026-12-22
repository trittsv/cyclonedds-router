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

#include "dds/ddsrt/log.h"

#include "dds__router_sertype.h"
#include "dds__router_writer.h"

dds_entity_t dds__router_create_topic (dds_entity_t participant, const char *name, const char *type_name, bool has_key, const struct dds__router_type *type, bool no_keyhash, const struct ddsi_sertype **sertype)
{
  struct ddsi_sertype *st = dds__router_sertype_new (type_name, has_key, type ? type->desc : NULL);
  if (st == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (no_keyhash)
    st->request_keyhash = 0;
  const dds_entity_t tp = dds_create_topic_sertype (participant, name, &st, NULL, NULL, NULL);
  if (tp < 0)
    ddsi_sertype_unref (st);
  *sertype = st;
  return tp;
}

void dds__router_writer_init (struct dds__router_writer *w)
{
  w->topic = w->writer = 0;
  w->sertype = NULL;
  w->needs_identity = false;
  w->assert_at = DDS_NEVER;
  w->assert_interval = 0;
}

dds_return_t dds__router_writer_create (struct dds__router_writer *w, const struct dds__router_writer_config *config)
{
  assert (w->writer == 0);
  dds_history_kind_t history = DDS_HISTORY_KEEP_LAST;
  dds_durability_kind_t durability = DDS_DURABILITY_VOLATILE;
  (void) dds_qget_history (config->qos, &history, NULL);
  (void) dds_qget_durability (config->qos, &durability);
  if (!config->has_identity)
  {
    /* Each sample is an instance of its own, so if the writer keeps samples for each instance it
       keeps all of them forever. */
    if (durability != DDS_DURABILITY_VOLATILE)
    {
      DDS_ERROR ("%s: can't forward data of a transient-local writer without a key hash or type information\n", config->source_topic);
      return DDS_RETCODE_PRECONDITION_NOT_MET;
    }
    history = DDS_HISTORY_KEEP_ALL;
    dds_qset_history (config->qos, history, 0);
  }

  const dds_entity_t topic = dds__router_create_topic (config->target, config->topic_name, config->type_name, config->has_key, config->type, config->no_keyhash, &w->sertype);
  if (topic < 0)
  {
    DDS_ERROR ("%s: creating topic %s failed: %s\n", config->source_topic, config->topic_name, dds_strretcode (topic));
    return DDS_RETCODE_ERROR;
  }
  const dds_entity_t writer = dds_create_writer (config->target, topic, config->qos, NULL);
  if (writer < 0)
  {
    DDS_ERROR ("%s: creating a writer for topic %s failed: %s\n", config->source_topic, config->topic_name, dds_strretcode (writer));
    (void) dds_delete (topic);
    return DDS_RETCODE_ERROR;
  }
  w->topic = topic;
  w->writer = writer;
  w->needs_identity = (history == DDS_HISTORY_KEEP_LAST || durability != DDS_DURABILITY_VOLATILE);
  /* The source writer asserting its liveliness without writing anything isn't visible, only the
     loss of its liveliness is. So this one must be alive until that happens. */
  dds_liveliness_kind_t liveliness;
  dds_duration_t lease;
  if (dds_qget_liveliness (config->qos, &liveliness, &lease) && liveliness != DDS_LIVELINESS_AUTOMATIC && lease != DDS_INFINITY)
  {
    w->assert_interval = lease / 3 + 1;
    w->assert_at = dds_time () + w->assert_interval;
  }
  return DDS_RETCODE_OK;
}

void dds__router_writer_delete (struct dds__router_writer *w)
{
  if (w->writer)
  {
    (void) dds_delete (w->writer);
    (void) dds_delete (w->topic);
  }
  dds__router_writer_init (w);
}

dds_return_t dds__router_writer_write (const struct dds__router_writer *w, const struct ddsi_serdata *serdata)
{
  struct ddsi_serdata *sd = dds__router_serdata_convert (w->sertype, serdata);
  if (sd == NULL)
    return DDS_RETCODE_NO_DATA;
  return dds_forwardcdr (w->writer, sd);
}

dds_time_t dds__router_writer_assert_liveliness (struct dds__router_writer *w, dds_time_t tnow)
{
  if (w->assert_at <= tnow)
  {
    (void) dds_assert_liveliness (w->writer);
    w->assert_at = tnow + w->assert_interval;
  }
  return w->assert_at;
}
