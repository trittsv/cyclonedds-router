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

#define MAX_EVENTS_PER_ROUND 256u

struct mirror {
  dds_instance_handle_t source; /* key */
  dds_entity_t topic;           /* a transform can give each mirror a different one */
  dds_entity_t writer;          /* 0 if there is none */
  const struct ddsi_sertype *sertype; /* owned by topic */
  ddsi_typeinfo_t *type_info;   /* of the source writer, NULL if it has none */
  bool ignored;                 /* source writer is of another group, so there won't be a writer */
  bool filtered;                /* a transform doesn't want the writer to be forwarded */
  bool failed;                  /* don't try again to create the writer until the source writer is lost */
  bool refused;                 /* failed because of missing instance identity */
  bool keep_last;
  bool transient_local;
  uint32_t matched_round;       /* last round in which the source writer still matched the reader */
  dds_time_t assert_at;         /* DDS_NEVER unless liveliness is manual */
  dds_duration_t assert_interval;
};

struct dds__router_bridge {
  dds_entity_t target;
  dds_entity_t source_topic;
  const struct dds__router_pipeline *pipeline;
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

  ddsrt_atomic_uint32_t n_mirrors; /* with a writer */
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
  return (uint32_t) ((a->source * UINT64_C (0x9e3779b97f4a7c15)) >> 32);
}

static bool mirror_equals (const void *va, const void *vb)
{
  const struct mirror *a = va, *b = vb;
  return a->source == b->source;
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

/* If there is reliable data that readers have yet to acknowledge this blocks for at most Cyclone's
   linger duration. That includes readers that haven't discovered the writer yet, so data isn't lost
   if a source writer exists only for a moment. */
static void mirror_delete_writer (struct dds__router_bridge *b, struct mirror *m)
{
  if (m->writer)
  {
    (void) dds_delete (m->writer);
    (void) dds_delete (m->topic);
    ddsrt_atomic_dec32 (&b->n_mirrors);
  }
  m->writer = m->topic = 0;
  m->assert_at = DDS_NEVER;
}

static dds_entity_t create_topic (dds_entity_t pp, const char *name, const struct dds__router_writer_group *group, const struct dds__router_type *type, bool no_keyhash, const struct ddsi_sertype **sertype)
{
  struct ddsi_sertype *st = dds__router_sertype_new (group->type_name, group->has_key, type ? type->desc : NULL);
  if (st == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (no_keyhash)
    st->request_keyhash = 0;
  const dds_entity_t tp = dds_create_topic_sertype (pp, name, &st, NULL, NULL, NULL);
  if (tp < 0)
    ddsi_sertype_unref (st);
  *sertype = st;
  return tp;
}

static void mirror_create_writer_ep (struct dds__router_bridge *b, struct mirror *m, bool has_identity, struct dds_router_endpoint *endpoint)
{
  if (b->pipeline && dds__router_pipeline_endpoint (b->pipeline, endpoint) != DDS_ROUTER_PASS)
  {
    m->filtered = true;
    return;
  }

  dds_qos_t *qos = endpoint->qos;
  dds_history_kind_t history = DDS_HISTORY_KEEP_LAST;
  dds_durability_kind_t durability = DDS_DURABILITY_VOLATILE;
  (void) dds_qget_history (qos, &history, NULL);
  (void) dds_qget_durability (qos, &durability);
  if (!has_identity)
  {
    /* Each sample is an instance of its own, so if the writer keeps samples for each instance it
       keeps all of them forever. */
    if (durability != DDS_DURABILITY_VOLATILE)
    {
      DDS_ERROR ("%s: can't forward data of a transient-local writer without a key hash or type information\n", b->group.topic_name);
      m->failed = m->refused = true;
      return;
    }
    history = DDS_HISTORY_KEEP_ALL;
    dds_qset_history (qos, history, 0);
  }

  m->failed = true;
  if ((m->topic = create_topic (b->target, endpoint->topic, &b->group, b->type, b->no_keyhash, &m->sertype)) < 0)
  {
    DDS_ERROR ("%s: creating topic %s failed: %s\n", b->group.topic_name, endpoint->topic, dds_strretcode (m->topic));
    m->topic = 0;
    return;
  }
  const dds_entity_t writer = dds_create_writer (b->target, m->topic, qos, NULL);
  if (writer < 0)
  {
    DDS_ERROR ("%s: creating a writer for topic %s failed: %s\n", b->group.topic_name, endpoint->topic, dds_strretcode (writer));
    (void) dds_delete (m->topic);
    m->topic = 0;
    return;
  }
  m->failed = false;
  m->writer = writer;
  m->keep_last = (history == DDS_HISTORY_KEEP_LAST);
  m->transient_local = (durability != DDS_DURABILITY_VOLATILE);
  /* The source writer asserting its liveliness without writing anything isn't visible, only the
     loss of its liveliness is. So the mirror must be alive until that happens. */
  dds_liveliness_kind_t liveliness;
  dds_duration_t lease;
  if (dds_qget_liveliness (qos, &liveliness, &lease) && liveliness != DDS_LIVELINESS_AUTOMATIC && lease != DDS_INFINITY)
  {
    m->assert_interval = lease / 3 + 1;
    m->assert_at = dds_time () + m->assert_interval;
    b->next_timer = min_time (b->next_timer, m->assert_at);
  }
  ddsrt_atomic_inc32 (&b->n_mirrors);
}

static void mirror_create_writer (struct dds__router_bridge *b, struct mirror *m, bool has_identity)
{
  assert (m->writer == 0);
  dds_builtintopic_endpoint_t *ep = dds__router_get_publication (b->publications, m->source);
  if (ep == NULL)
  {
    DDS_ERROR ("%s: QoS of source writer is unknown\n", b->group.topic_name);
    m->failed = true;
    return;
  }
  struct dds__router_writer_group group;
  dds__router_writer_group_init (&group, ep, dds__router_pipeline_needs_type (b->pipeline));
  m->ignored = !dds__router_writer_group_equal (&group, &b->group);
  dds__router_writer_group_fini (&group);
  if (!m->ignored)
  {
    const ddsi_typeinfo_t *type_info = dds__router_get_type_info (ep);
    if (m->type_info == NULL && type_info != NULL)
      m->type_info = ddsi_typeinfo_dup (type_info);
    struct dds_router_endpoint endpoint = {
      .source_topic = b->group.topic_name, .type_name = b->group.type_name, .type = b->type,
      .topic = ddsrt_strdup (b->group.topic_name), .qos = ep->qos
    };
    mirror_create_writer_ep (b, m, has_identity, &endpoint);
    ddsrt_free (endpoint.topic);
  }
  dds_builtintopic_free_endpoint (ep);
}

static struct mirror *mirror_lookup (const struct dds__router_bridge *b, dds_instance_handle_t source)
{
  const struct mirror template = { .source = source };
  return ddsrt_hh_lookup (b->mirrors, &template);
}

static struct mirror *mirror_new (struct dds__router_bridge *b, dds_instance_handle_t source)
{
  struct mirror *m = ddsrt_malloc (sizeof (*m));
  memset (m, 0, sizeof (*m));
  m->source = source;
  m->assert_at = DDS_NEVER;
  ddsrt_hh_add_absent (b->mirrors, m);
  mirror_create_writer (b, m, true);
  return m;
}

static void mirror_free (void *vm, void *vb)
{
  struct mirror *m = vm;
  mirror_delete_writer (vb, m);
  if (m->type_info)
    ddsi_typeinfo_free (m->type_info);
  ddsrt_free (m);
}

/*** forwarding ***/

static void source_writer_lost (struct dds__router_bridge *b, dds_instance_handle_t source)
{
  /* The mirror itself remains until the source writer no longer matches: if it only lost its
     liveliness there should be no new writer unless there is new data. */
  struct mirror *m = mirror_lookup (b, source);
  if (m == NULL)
    return;
  m->failed = m->refused = m->filtered = false;
  mirror_delete_writer (b, m);
}

static void write_sample (struct dds__router_bridge *b, const struct mirror *m, struct ddsi_serdata *serdata)
{
  struct dds_router_sample sample = {
    .serdata = ddsi_serdata_ref (serdata), .source_topic = b->group.topic_name, .type_name = b->group.type_name,
    .type = b->type, .type_info = m->type_info
  };
  struct ddsi_serdata *sd;
  if (b->pipeline && dds__router_pipeline_sample (b->pipeline, &sample) != DDS_ROUTER_PASS)
    ddsrt_atomic_inc64 (&b->filtered);
  else if ((sd = dds__router_serdata_convert (m->sertype, sample.serdata)) == NULL)
    ddsrt_atomic_inc64 (&b->no_payload);
  else if (dds_forwardcdr (m->writer, sd) != DDS_RETCODE_OK)
    ddsrt_atomic_inc64 (&b->write_failed);
  else
    ddsrt_atomic_inc64 (&b->forwarded);
  ddsi_serdata_unref (sample.serdata);
}

static void forward (struct dds__router_bridge *b, const struct dds__router_event *ev)
{
  const bool has_identity = (dds__router_serdata_identity (ev->serdata) != DDS__ROUTER_IDENTITY_NONE);
  struct mirror *m = mirror_lookup (b, ev->writer_handle);
  if (m == NULL)
    m = mirror_new (b, ev->writer_handle);
  if (m->writer != 0 && !has_identity && (m->keep_last || m->transient_local))
    mirror_delete_writer (b, m); /* only now is it known that this doesn't work */
  if (m->writer == 0 && !m->failed && !m->ignored && !m->filtered)
    mirror_create_writer (b, m, has_identity);

  if (m->ignored)
    ddsrt_atomic_inc64 (&b->ignored);
  else if (m->filtered)
    ddsrt_atomic_inc64 (&b->filtered);
  else if (m->writer == 0)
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
    if (m->assert_at <= tnow)
    {
      (void) dds_assert_liveliness (m->writer);
      m->assert_at = tnow + m->assert_interval;
    }
    b->next_timer = min_time (b->next_timer, m->assert_at);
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
    if (m->writer != 0 || m->matched_round == b->round)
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
  if ((b->source_topic = create_topic (config->source, config->group->topic_name, config->group, b->type, config->no_keyhash, &source_sertype)) < 0)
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
  b->pipeline = config->pipeline;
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
