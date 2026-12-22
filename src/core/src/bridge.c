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
#include <string.h>

#include "dds/ddsi/ddsi_protocol.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/atomics.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/hopscotch.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"

#include "dds__router_bridge.h"
#include "dds__router_sertype.h"
#include "dds__router_writer.h"

#define MAX_EVENTS_PER_ROUND 256u

struct mirror {
  dds_instance_handle_t handle; /* of the source writer, key */
  struct dds__router_source *source; /* NULL unless there is a writer, or a sink */
  struct dds__router_writer w;
  bool ignored;                 /* source writer is of another group, so there won't be a writer */
  bool filtered;                /* a transform doesn't want the writer to be forwarded */
  bool failed;                  /* don't try again to create the writer until the source writer is lost */
  bool refused;                 /* failed because of missing instance identity */
  uint32_t matched_round;       /* last round in which the source writer still matched the reader */
};

struct dds__router_bridge {
  dds_entity_t target;
  struct dds__router_domain_info source_domain;
  dds_entity_t source_topic;
  const struct dds__router_pipeline *pipeline;
  const struct dds__router_sink *sink;
  bool needs_type;
  struct dds__router_type *type;
  bool no_keyhash;
  dds_entity_t reader;
  struct dds_rhc *cache; /* owned by reader */
  dds_entity_t publications; /* owned by the edge */
  struct dds__router_writer_group group;

  struct ddsrt_hh *mirrors;
  uint32_t round;
  dds_time_t next_timer;
  dds_instance_handle_t *matched; /* only for avoiding allocating it each time */
  uint32_t matched_size;

  ddsrt_atomic_uint32_t n_mirrors; /* with a source */
  ddsrt_atomic_uint64_t forwarded;
  ddsrt_atomic_uint64_t ignored;
  ddsrt_atomic_uint64_t filtered;
  ddsrt_atomic_uint64_t no_mirror;
  ddsrt_atomic_uint64_t no_identity;
  ddsrt_atomic_uint64_t no_payload;
  ddsrt_atomic_uint64_t write_failed;
};

static uint32_t mirror_hash (const void *va)
{
  const struct mirror *a = va;
  return (uint32_t) ((a->handle * UINT64_C (0x9e3779b97f4a7c15)) >> 32);
}

static bool mirror_equals (const void *va, const void *vb)
{
  const struct mirror *a = va, *b = vb;
  return a->handle == b->handle;
}

static dds_time_t min_time (dds_time_t a, dds_time_t b)
{
  return a < b ? a : b;
}

/*** writer groups ***/

void dds__router_writer_group_init (struct dds__router_writer_group *group, const dds_builtintopic_endpoint_t *writer, bool needs_type)
{
  dds_reliability_kind_t reliability = DDS_RELIABILITY_BEST_EFFORT;
  dds_durability_kind_t durability = DDS_DURABILITY_VOLATILE;
  dds_ownership_kind_t ownership = DDS_OWNERSHIP_SHARED;
  (void) dds_qget_reliability (writer->qos, &reliability, NULL);
  (void) dds_qget_durability (writer->qos, &durability);
  (void) dds_qget_ownership (writer->qos, &ownership);
  group->topic_name = ddsrt_strdup (writer->topic_name);
  group->type_name = ddsrt_strdup (writer->type_name);
  /* the last octet of the GUID is the kind of entity, for which the specification defines whether
     it has a key */
  group->has_key = ((writer->key.v[15] & DDSI_ENTITYID_KIND_MASK) == DDSI_ENTITYID_KIND_WRITER_WITH_KEY);
  group->reliable = (reliability == DDS_RELIABILITY_RELIABLE);
  group->transient_local = (durability != DDS_DURABILITY_VOLATILE);
  group->exclusive = (ownership == DDS_OWNERSHIP_EXCLUSIVE);
  group->typed = needs_type || (group->has_key && group->transient_local);
  const ddsi_typeinfo_t *type_info = group->typed ? dds__router_get_type_info (writer) : NULL;
  group->type_info = type_info ? ddsi_typeinfo_dup (type_info) : NULL;
}

void dds__router_writer_group_fini (struct dds__router_writer_group *group)
{
  ddsrt_free (group->topic_name);
  ddsrt_free (group->type_name);
  if (group->type_info)
    ddsi_typeinfo_free (group->type_info);
}

bool dds__router_writer_group_equal (const struct dds__router_writer_group *a, const struct dds__router_writer_group *b)
{
  return a->has_key == b->has_key && a->reliable == b->reliable && a->transient_local == b->transient_local &&
    a->exclusive == b->exclusive && strcmp (a->topic_name, b->topic_name) == 0 && strcmp (a->type_name, b->type_name) == 0 &&
    a->typed == b->typed && dds__router_type_info_equal (a->type_info, b->type_info);
}

static dds_qos_t *create_reader_qos (const struct dds__router_writer_group *group)
{
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_reliability (qos, group->reliable ? DDS_RELIABILITY_RELIABLE : DDS_RELIABILITY_BEST_EFFORT, DDS_INFINITY);
  dds_qset_durability (qos, group->transient_local ? DDS_DURABILITY_TRANSIENT_LOCAL : DDS_DURABILITY_VOLATILE);
  dds_qset_ownership (qos, group->exclusive ? DDS_OWNERSHIP_EXCLUSIVE : DDS_OWNERSHIP_SHARED);
  dds_qset_history (qos, DDS_HISTORY_KEEP_ALL, 0);
  dds_qset_partition1 (qos, "*"); /* includes the default partition */
  dds_qset_ignorelocal (qos, DDS_IGNORELOCAL_PARTICIPANT);
  return qos;
}

dds_builtintopic_endpoint_t *dds__router_get_publication (dds_entity_t publications, dds_instance_handle_t writer)
{
  /* zero-initialized: freeing it has to be possible if there is no data */
  dds_builtintopic_endpoint_t *ep = dds_alloc (sizeof (*ep));
  memset (ep, 0, sizeof (*ep));
  void *sample = ep;
  dds_sample_info_t si;
  if (dds_peek_instance (publications, &sample, &si, 1, 1, writer) == 1 && si.valid_data)
    return ep;
  dds_builtintopic_free_endpoint (ep);
  return NULL;
}

/*** mirrors ***/

static void mirror_disable (struct dds__router_bridge *b, struct mirror *m)
{
  if (m->source == NULL)
    return;
  if (b->sink)
    b->sink->source_lost (b->sink->arg, m->source);
  dds__router_writer_delete (&m->w);
  dds__router_source_unref (m->source);
  m->source = NULL;
  ddsrt_atomic_dec32 (&b->n_mirrors);
}

static void mirror_create_writer (struct dds__router_bridge *b, struct mirror *m, const struct dds__router_source *source, dds_qos_t *qos, bool has_identity)
{
  struct dds_router_endpoint endpoint = {
    .source_topic = source->topic_name, .type_name = source->type_name, .type = source->type,
    .topic = ddsrt_strdup (source->topic_name), .qos = qos
  };
  if (b->pipeline && dds__router_pipeline_endpoint (b->pipeline, &endpoint) != DDS_ROUTER_PASS)
    m->filtered = true;
  else
  {
    const struct dds__router_writer_config config = {
      .target = b->target, .source_topic = source->topic_name, .topic_name = endpoint.topic, .type_name = source->type_name,
      .has_key = source->has_key, .type = source->type, .no_keyhash = b->no_keyhash, .has_identity = has_identity, .qos = qos
    };
    const dds_return_t rc = dds__router_writer_create (&m->w, &config);
    m->failed = (rc != DDS_RETCODE_OK);
    m->refused = (rc == DDS_RETCODE_PRECONDITION_NOT_MET);
    b->next_timer = min_time (b->next_timer, m->w.assert_at);
  }
  ddsrt_free (endpoint.topic);
}

static void mirror_enable (struct dds__router_bridge *b, struct mirror *m, bool has_identity)
{
  assert (m->source == NULL);
  dds_builtintopic_endpoint_t *ep = dds__router_get_publication (b->publications, m->handle);
  if (ep == NULL)
  {
    DDS_ERROR ("%s: QoS of source writer is unknown\n", b->group.topic_name);
    m->failed = true;
    return;
  }
  struct dds__router_writer_group group;
  dds__router_writer_group_init (&group, ep, b->needs_type);
  m->ignored = !dds__router_writer_group_equal (&group, &b->group);
  dds__router_writer_group_fini (&group);
  if (!m->ignored)
  {
    struct dds__router_source *source = dds__router_source_new (ep, m->handle, b->group.has_key, b->type, &b->source_domain);
    if (b->sink == NULL)
      mirror_create_writer (b, m, source, ep->qos, has_identity);
    if (m->filtered || m->failed)
      dds__router_source_unref (source);
    else
    {
      m->source = source;
      ddsrt_atomic_inc32 (&b->n_mirrors);
    }
  }
  dds_builtintopic_free_endpoint (ep);
}

static struct mirror *mirror_lookup (const struct dds__router_bridge *b, dds_instance_handle_t handle)
{
  const struct mirror template = { .handle = handle };
  return ddsrt_hh_lookup (b->mirrors, &template);
}

static struct mirror *mirror_new (struct dds__router_bridge *b, dds_instance_handle_t handle)
{
  struct mirror *m = ddsrt_malloc (sizeof (*m));
  memset (m, 0, sizeof (*m));
  m->handle = handle;
  dds__router_writer_init (&m->w);
  ddsrt_hh_add_absent (b->mirrors, m);
  mirror_enable (b, m, true);
  return m;
}

static void mirror_free (void *vm, void *vb)
{
  struct mirror *m = vm;
  mirror_disable (vb, m);
  ddsrt_free (m);
}

/*** forwarding ***/

static void source_writer_lost (struct dds__router_bridge *b, dds_instance_handle_t handle)
{
  /* The mirror itself remains until the source writer no longer matches: if it only lost its
     liveliness there should be no new writer unless there is new data. */
  struct mirror *m = mirror_lookup (b, handle);
  if (m == NULL)
    return;
  m->failed = m->refused = m->filtered = false;
  mirror_disable (b, m);
}

static void write_sample (struct dds__router_bridge *b, const struct mirror *m, struct ddsi_serdata *serdata)
{
  struct dds_router_sample sample = { .serdata = ddsi_serdata_ref (serdata), .source = m->source };
  dds_return_t rc = DDS_RETCODE_OK;
  if (b->sink)
    b->sink->sample (b->sink->arg, &sample);
  else if (b->pipeline && dds__router_pipeline_sample (b->pipeline, &sample) != DDS_ROUTER_PASS)
  {
    ddsrt_atomic_inc64 (&b->filtered);
    ddsi_serdata_unref (sample.serdata);
    return;
  }
  else
    rc = dds__router_writer_write (&m->w, sample.serdata);
  ddsrt_atomic_inc64 ((rc == DDS_RETCODE_OK) ? &b->forwarded : (rc == DDS_RETCODE_NO_DATA) ? &b->no_payload : &b->write_failed);
  ddsi_serdata_unref (sample.serdata);
}

static void forward (struct dds__router_bridge *b, const struct dds__router_event *ev)
{
  const bool has_identity = (dds__router_serdata_identity (ev->serdata) != DDS__ROUTER_IDENTITY_NONE);
  struct mirror *m = mirror_lookup (b, ev->writer_handle);
  if (m == NULL)
    m = mirror_new (b, ev->writer_handle);
  if (m->w.needs_identity && !has_identity)
    mirror_disable (b, m); /* only now is it known that this doesn't work */
  if (m->source == NULL && !m->failed && !m->ignored && !m->filtered)
    mirror_enable (b, m, has_identity);

  if (m->ignored)
    ddsrt_atomic_inc64 (&b->ignored);
  else if (m->filtered)
    ddsrt_atomic_inc64 (&b->filtered);
  else if (m->source == NULL)
    ddsrt_atomic_inc64 (m->refused ? &b->no_identity : &b->no_mirror);
  else
    write_sample (b, m, ev->serdata);
}

bool dds__router_bridge_forward (struct dds__router_bridge *b)
{
  /* One at a time: writing can take long, and while it does the others should remain subject to the
     limits of the cache. */
  struct dds__router_event ev;
  uint32_t n = 0;
  while (n < MAX_EVENTS_PER_ROUND && dds__router_reader_cache_take (b->cache, &ev, 1) > 0)
  {
    if (ev.serdata == NULL)
      source_writer_lost (b, ev.writer_handle);
    else
    {
      forward (b, &ev);
      ddsi_serdata_unref (ev.serdata);
    }
    n++;
  }
  return n < MAX_EVENTS_PER_ROUND;
}

dds_time_t dds__router_bridge_handle_timers (struct dds__router_bridge *b, dds_time_t tnow)
{
  if (tnow < b->next_timer)
    return b->next_timer;
  b->next_timer = DDS_NEVER;
  struct ddsrt_hh_iter it;
  for (struct mirror *m = ddsrt_hh_iter_first (b->mirrors, &it); m != NULL; m = ddsrt_hh_iter_next (&it))
  {
    b->next_timer = min_time (b->next_timer, dds__router_writer_assert_liveliness (&m->w, tnow));
  }
  return b->next_timer;
}

void dds__router_bridge_update_matched (struct dds__router_bridge *b)
{
  dds_return_t n;
  while ((n = dds_get_matched_publications (b->reader, b->matched, b->matched_size)) > (dds_return_t) b->matched_size)
  {
    b->matched_size = (uint32_t) n + 4;
    b->matched = ddsrt_realloc (b->matched, b->matched_size * sizeof (*b->matched));
  }
  b->round++;
  for (dds_return_t i = 0; i < n; i++)
  {
    /* Creating the mirror right away gives it a head start for being discovered before there is
       data */
    struct mirror *m = mirror_lookup (b, b->matched[i]);
    if (m == NULL)
      m = mirror_new (b, b->matched[i]);
    m->matched_round = b->round;
  }
}

bool dds__router_bridge_is_matched (const struct dds__router_bridge *b, dds_instance_handle_t writer)
{
  const struct mirror *m = mirror_lookup (b, writer);
  return m != NULL && m->matched_round == b->round;
}

bool dds__router_bridge_cleanup (struct dds__router_bridge *b)
{
  bool any = false;
  struct ddsrt_hh_iter it;
  for (struct mirror *m = ddsrt_hh_iter_first (b->mirrors, &it); m != NULL; m = ddsrt_hh_iter_next (&it))
  {
    if (m->source != NULL || m->matched_round == b->round)
      any = true;
    else
    {
      ddsrt_hh_remove_present (b->mirrors, m);
      mirror_free (m, b);
    }
  }
  return !any;
}

/*** creating and freeing ***/

static dds_return_t create_entities (struct dds__router_bridge *b, const struct dds__router_bridge_config *config)
{
  const struct ddsi_sertype *source_sertype;
  if ((b->source_topic = dds__router_create_topic (config->source, config->group->topic_name, config->group->type_name, config->group->has_key, b->type, config->no_keyhash, &source_sertype)) < 0)
    return b->source_topic;

  dds_qos_t *qos = create_reader_qos (config->group);
  b->cache = dds__router_reader_cache_new (config->max_samples, config->overflow);
  b->reader = dds_create_reader_rhc (config->source, b->source_topic, qos, NULL, b->cache);
  dds_delete_qos (qos);
  if (b->reader < 0)
  {
    dds_rhc_free (b->cache);
    return b->reader;
  }
  return dds_set_status_mask (b->reader, DDS_DATA_AVAILABLE_STATUS | DDS_SUBSCRIPTION_MATCHED_STATUS);
}

dds_return_t dds__router_bridge_new (struct dds__router_bridge **bridge, const struct dds__router_bridge_config *config)
{
  struct dds__router_bridge *b = ddsrt_malloc (sizeof (*b));
  memset (b, 0, sizeof (*b));
  b->target = config->target;
  b->publications = config->publications;
  b->source_domain = config->source_domain;
  b->pipeline = config->pipeline;
  b->sink = config->sink;
  b->needs_type = config->needs_type;
  b->type = config->type;
  b->no_keyhash = config->no_keyhash;
  b->group = *config->group;
  b->group.topic_name = ddsrt_strdup (config->group->topic_name);
  b->group.type_name = ddsrt_strdup (config->group->type_name);
  b->group.type_info = config->group->type_info ? ddsi_typeinfo_dup (config->group->type_info) : NULL;
  b->mirrors = ddsrt_hh_new (1, mirror_hash, mirror_equals);
  b->next_timer = DDS_NEVER;
  const dds_return_t rc = create_entities (b, config);
  if (rc != DDS_RETCODE_OK)
  {
    b->type = NULL;
    dds__router_bridge_free (b);
    return rc;
  }
  *bridge = b;
  return DDS_RETCODE_OK;
}

void dds__router_bridge_free (struct dds__router_bridge *bridge)
{
  ddsrt_hh_enum (bridge->mirrors, mirror_free, bridge);
  ddsrt_hh_free (bridge->mirrors);
  const dds_entity_t entities[] = { bridge->reader, bridge->source_topic };
  for (size_t i = 0; i < sizeof (entities) / sizeof (entities[0]); i++)
    if (entities[i] > 0)
      (void) dds_delete (entities[i]);
  dds__router_type_free (bridge->type);
  ddsrt_free (bridge->matched);
  dds__router_writer_group_fini (&bridge->group);
  ddsrt_free (bridge);
}

const struct dds__router_writer_group *dds__router_bridge_group (const struct dds__router_bridge *bridge)
{
  return &bridge->group;
}

dds_entity_t dds__router_bridge_reader (const struct dds__router_bridge *bridge)
{
  return bridge->reader;
}

void dds__router_bridge_get_stats (struct dds__router_bridge *bridge, struct dds__router_bridge_stats *stats)
{
  dds__router_reader_cache_get_stats (bridge->cache, &stats->input);
  stats->mirrors = ddsrt_atomic_ld32 (&bridge->n_mirrors);
  stats->forwarded = ddsrt_atomic_ld64 (&bridge->forwarded);
  stats->ignored = ddsrt_atomic_ld64 (&bridge->ignored);
  stats->filtered = ddsrt_atomic_ld64 (&bridge->filtered);
  stats->no_mirror = ddsrt_atomic_ld64 (&bridge->no_mirror);
  stats->no_identity = ddsrt_atomic_ld64 (&bridge->no_identity);
  stats->no_payload = ddsrt_atomic_ld64 (&bridge->no_payload);
  stats->write_failed = ddsrt_atomic_ld64 (&bridge->write_failed);
}
