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

#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/atomics.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/hopscotch.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"
#include "dds/ddsrt/threads.h"

#include "dds__router_bridge.h"
#include "dds__router_sertype.h"

#define EVENTS_PER_TAKE 32u

/* Limits how long other tasks have to wait if data keeps coming in */
#define MAX_EVENTS_PER_ROUND 1024u

struct mirror {
  dds_instance_handle_t source; /* key */
  dds_entity_t writer;          /* 0 if there is none */
  bool failed;                  /* don't try again to create the writer until the source writer is lost */
  bool refused;                 /* failed because of missing instance identity */
  bool keep_last;
  bool transient_local;
  uint32_t matched_round;       /* last round in which the source writer still matched the reader */
  dds_time_t assert_at;         /* DDS_NEVER unless liveliness is manual */
  dds_duration_t assert_interval;
};

struct handles {
  uint32_t n;
  uint32_t size;
  dds_instance_handle_t *hs;
};

struct dds__router_bridge {
  dds_entity_t target;
  dds_entity_t source_topic;
  dds_entity_t target_topic;
  const struct ddsi_sertype *target_sertype; /* owned by target_topic */
  dds_entity_t reader;
  struct dds_rhc *cache; /* owned by reader */
  dds_entity_t publications; /* reader for DCPSPublication */
  dds_entity_t waitset;
  char *topic_name;

  bool running;
  ddsrt_thread_t thread;
  ddsrt_atomic_uint32_t stop;

  /* only used by the thread while it is running */
  struct ddsrt_hh *mirrors;
  uint32_t round;
  dds_time_t next_timer;

  ddsrt_atomic_uint32_t n_mirrors; /* with a writer */
  ddsrt_atomic_uint64_t forwarded;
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

/*** publications ***/

/* Cyclone writes the QoS of a writer to DCPSPublication before matching it with any reader. So once
   there is data its QoS is available from there, and because of the instance still having a sample
   it remains so after the writer is gone, until it is taken. That must not be done before all data
   of the writer has been processed. */

static dds_qos_t *get_source_qos (const struct dds__router_bridge *b, dds_instance_handle_t source)
{
  void *sample = NULL;
  dds_sample_info_t si;
  dds_qos_t *qos = NULL;
  const dds_return_t n = dds_read_instance (b->publications, &sample, &si, 1, 1, source);
  if (n <= 0)
    return NULL;
  const dds_builtintopic_endpoint_t *ep = sample;
  if (si.valid_data && ep->qos != NULL)
  {
    qos = dds_create_qos ();
    (void) dds_copy_qos (qos, ep->qos);
  }
  (void) dds_return_loan (b->publications, &sample, n);
  return qos;
}

static dds_return_t collect_handle (void *varg, const dds_sample_info_t *si, const struct ddsi_sertype *st, struct ddsi_serdata *sd)
{
  struct handles *arg = varg;
  (void) st; (void) sd;
  /* there can be two samples for an instance */
  if (arg->n > 0 && arg->hs[arg->n - 1] == si->instance_handle)
    return DDS_RETCODE_OK;
  if (arg->n == arg->size)
  {
    arg->size = arg->size ? 2 * arg->size : 16;
    arg->hs = ddsrt_realloc (arg->hs, arg->size * sizeof (*arg->hs));
  }
  arg->hs[arg->n++] = si->instance_handle;
  return DDS_RETCODE_OK;
}

static dds_return_t collect_nothing (void *varg, const dds_sample_info_t *si, const struct ddsi_sertype *st, struct ddsi_serdata *sd)
{
  (void) varg; (void) si; (void) st; (void) sd;
  return DDS_RETCODE_OK;
}

#define NOT_ALIVE_STATE (DDS_ANY_SAMPLE_STATE | DDS_ANY_VIEW_STATE | DDS_NOT_ALIVE_DISPOSED_INSTANCE_STATE | DDS_NOT_ALIVE_NO_WRITERS_INSTANCE_STATE)

static void get_deleted_publications (const struct dds__router_bridge *b, struct handles *deleted)
{
  (void) dds_read_with_collector (b->publications, INT32_MAX, DDS_HANDLE_NIL, NOT_ALIVE_STATE, collect_handle, deleted);
}

static void forget_publication (const struct dds__router_bridge *b, dds_instance_handle_t source)
{
  /* does nothing if it reappeared in the meantime */
  (void) dds_take_with_collector (b->publications, INT32_MAX, source, NOT_ALIVE_STATE, collect_nothing, NULL);
}

static void get_matched_publications (const struct dds__router_bridge *b, struct handles *matched)
{
  dds_return_t n;
  while ((n = dds_get_matched_publications (b->reader, matched->hs, matched->size)) > (dds_return_t) matched->size)
  {
    matched->size = (uint32_t) n + 16;
    matched->hs = ddsrt_realloc (matched->hs, matched->size * sizeof (*matched->hs));
  }
  matched->n = (n > 0) ? (uint32_t) n : 0;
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
    ddsrt_atomic_dec32 (&b->n_mirrors);
  }
  m->writer = 0;
  m->assert_at = DDS_NEVER;
}

static void mirror_create_writer (struct dds__router_bridge *b, struct mirror *m, bool has_identity)
{
  assert (m->writer == 0);
  dds_qos_t *qos = get_source_qos (b, m->source);
  if (qos == NULL)
  {
    DDS_ERROR ("%s: QoS of source writer is unknown\n", b->topic_name);
    m->failed = true;
    return;
  }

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
      DDS_ERROR ("%s: can't forward data of a transient-local writer without a key hash or type information\n", b->topic_name);
      dds_delete_qos (qos);
      m->failed = m->refused = true;
      return;
    }
    history = DDS_HISTORY_KEEP_ALL;
    dds_qset_history (qos, history, 0);
  }

  const dds_entity_t writer = dds_create_writer (b->target, b->target_topic, qos, NULL);
  if (writer < 0)
  {
    DDS_ERROR ("%s: creating the writer failed: %s\n", b->topic_name, dds_strretcode (writer));
    m->failed = true;
  }
  else
  {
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
  dds_delete_qos (qos);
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
  mirror_delete_writer (vb, vm);
  ddsrt_free (vm);
}

/*** thread ***/

static void source_writer_lost (struct dds__router_bridge *b, dds_instance_handle_t source)
{
  /* The mirror itself remains until the source writer no longer matches: if it only lost its
     liveliness there should be no new writer unless there is new data. */
  struct mirror *m = mirror_lookup (b, source);
  if (m == NULL)
    return;
  m->failed = m->refused = false;
  mirror_delete_writer (b, m);
}

static void forward (struct dds__router_bridge *b, const struct dds__router_event *ev)
{
  const bool has_identity = (dds__router_serdata_identity (ev->serdata) != DDS__ROUTER_IDENTITY_NONE);
  struct mirror *m = mirror_lookup (b, ev->writer_handle);
  if (m == NULL)
    m = mirror_new (b, ev->writer_handle);
  if (m->writer != 0 && !has_identity && (m->keep_last || m->transient_local))
    mirror_delete_writer (b, m); /* only now is it known that this doesn't work */
  if (m->writer == 0 && !m->failed)
    mirror_create_writer (b, m, has_identity);

  struct ddsi_serdata *sd;
  if (m->writer == 0)
    ddsrt_atomic_inc64 (m->refused ? &b->no_identity : &b->no_mirror);
  else if ((sd = dds__router_serdata_convert (b->target_sertype, ev->serdata)) == NULL)
    ddsrt_atomic_inc64 (&b->no_payload);
  else if (dds_forwardcdr (m->writer, sd) != DDS_RETCODE_OK)
    ddsrt_atomic_inc64 (&b->write_failed);
  else
    ddsrt_atomic_inc64 (&b->forwarded);
}

/* Returns whether everything that was in the cache at the time of calling has been processed */
static bool forward_events (struct dds__router_bridge *b)
{
  struct dds__router_event events[EVENTS_PER_TAKE];
  uint32_t n, total = 0;
  while (total < MAX_EVENTS_PER_ROUND && (n = dds__router_reader_cache_take (b->cache, events, EVENTS_PER_TAKE)) > 0)
  {
    for (uint32_t i = 0; i < n; i++)
    {
      if (events[i].serdata == NULL)
        source_writer_lost (b, events[i].writer_handle);
      else
      {
        forward (b, &events[i]);
        ddsi_serdata_unref (events[i].serdata);
      }
    }
    total += n;
  }
  return total < MAX_EVENTS_PER_ROUND;
}

static void handle_timers (struct dds__router_bridge *b)
{
  const dds_time_t tnow = dds_time ();
  if (tnow < b->next_timer)
    return;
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
}

/* Removes what is no longer needed, all data received before "matched" was determined must have
   been processed. */
static void cleanup (struct dds__router_bridge *b, const struct handles *deleted)
{
  for (uint32_t i = 0; i < deleted->n; i++)
  {
    /* All matching source writers have a mirror. A deleted one that doesn't match may never have
       matched, or it no longer does. In either case there won't be any more data. */
    const struct mirror *m = mirror_lookup (b, deleted->hs[i]);
    if (m == NULL || m->matched_round != b->round)
      forget_publication (b, deleted->hs[i]);
  }
  struct ddsrt_hh_iter it;
  for (struct mirror *m = ddsrt_hh_iter_first (b->mirrors, &it); m != NULL; m = ddsrt_hh_iter_next (&it))
  {
    if (m->writer == 0 && m->matched_round != b->round)
    {
      ddsrt_hh_remove_present (b->mirrors, m);
      ddsrt_free (m);
    }
  }
}

static uint32_t bridge_thread (void *varg)
{
  struct dds__router_bridge *b = varg;
  struct handles deleted = { 0, 0, NULL }, matched = { 0, 0, NULL };
  bool check_writers = true, done = false;
  while (!ddsrt_atomic_ld32 (&b->stop))
  {
    dds_attach_t triggered[3];
    const dds_return_t n = dds_waitset_wait_until (b->waitset, triggered, 3, done ? b->next_timer : 0);
    for (dds_return_t i = 0; i < n && i < 3; i++)
      if (triggered[i] == (dds_attach_t) b->publications)
        check_writers = true;

    /* Statuses must be reset before looking at what changed */
    uint32_t status = 0;
    (void) dds_take_status (b->reader, &status, DDS_DATA_AVAILABLE_STATUS | DDS_SUBSCRIPTION_MATCHED_STATUS);
    if (status & DDS_SUBSCRIPTION_MATCHED_STATUS)
      check_writers = true;

    if (check_writers)
    {
      /* The order matters: a writer that is deleted and then found not to match (anymore) has
         all its data in the cache */
      deleted.n = 0;
      get_deleted_publications (b, &deleted);
      get_matched_publications (b, &matched);
      b->round++;
      for (uint32_t i = 0; i < matched.n; i++)
      {
        /* Creating the mirror right away gives it a head start for being discovered before there
           is data */
        struct mirror *m = mirror_lookup (b, matched.hs[i]);
        if (m == NULL)
          m = mirror_new (b, matched.hs[i]);
        m->matched_round = b->round;
      }
    }
    done = forward_events (b);
    handle_timers (b);
    if (check_writers && done)
    {
      cleanup (b, &deleted);
      check_writers = false;
    }
  }
  ddsrt_free (deleted.hs);
  ddsrt_free (matched.hs);
  return 0;
}

/*** interface ***/

static dds_entity_t create_topic (dds_entity_t pp, const struct dds__router_bridge_config *config, const struct ddsi_sertype **sertype)
{
  struct ddsi_sertype *st = dds__router_sertype_new (config->type_name, config->has_key, config->desc);
  if (st == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (config->no_keyhash)
    st->request_keyhash = 0;
  const dds_entity_t tp = dds_create_topic_sertype (pp, config->topic_name, &st, NULL, NULL, NULL);
  if (tp < 0)
    ddsi_sertype_unref (st);
  *sertype = st;
  return tp;
}

static dds_return_t create_entities (struct dds__router_bridge *b, const struct dds__router_bridge_config *config)
{
  const struct ddsi_sertype *source_sertype;
  dds_return_t rc;
  if ((b->source_topic = create_topic (config->source, config, &source_sertype)) < 0)
    return b->source_topic;
  if ((b->target_topic = create_topic (config->target, config, &b->target_sertype)) < 0)
    return b->target_topic;

  /* First the publications, else some could be missing */
  if ((b->publications = dds_create_reader (config->source, DDS_BUILTIN_TOPIC_DCPSPUBLICATION, NULL, NULL)) < 0)
    return b->publications;

  dds_qos_t *qos = dds_create_qos ();
  if (config->reader_qos)
    (void) dds_copy_qos (qos, config->reader_qos);
  dds_qset_ignorelocal (qos, DDS_IGNORELOCAL_PARTICIPANT);
  b->cache = dds__router_reader_cache_new (config->max_samples, config->overflow);
  b->reader = dds_create_reader_rhc (config->source, b->source_topic, qos, NULL, b->cache);
  dds_delete_qos (qos);
  if (b->reader < 0)
  {
    dds_rhc_free (b->cache);
    return b->reader;
  }

  if ((b->waitset = dds_create_waitset (DDS_CYCLONEDDS_HANDLE)) < 0)
    return b->waitset;
  if ((rc = dds_set_status_mask (b->reader, DDS_DATA_AVAILABLE_STATUS | DDS_SUBSCRIPTION_MATCHED_STATUS)) < 0 ||
      (rc = dds_set_status_mask (b->publications, DDS_DATA_AVAILABLE_STATUS)) < 0 ||
      (rc = dds_waitset_attach (b->waitset, b->reader, (dds_attach_t) b->reader)) < 0 ||
      (rc = dds_waitset_attach (b->waitset, b->publications, (dds_attach_t) b->publications)) < 0 ||
      (rc = dds_waitset_attach (b->waitset, b->waitset, (dds_attach_t) b->waitset)) < 0)
    return rc;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_bridge_new (struct dds__router_bridge **bridge, const struct dds__router_bridge_config *config)
{
  struct dds__router_bridge *b = ddsrt_malloc (sizeof (*b));
  memset (b, 0, sizeof (*b));
  b->target = config->target;
  b->topic_name = ddsrt_strdup (config->topic_name);
  b->mirrors = ddsrt_hh_new (1, mirror_hash, mirror_equals);
  b->next_timer = DDS_NEVER;
  const dds_return_t rc = create_entities (b, config);
  if (rc != DDS_RETCODE_OK)
  {
    dds__router_bridge_free (b);
    return rc;
  }
  *bridge = b;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_bridge_start (struct dds__router_bridge *bridge)
{
  assert (!bridge->running);
  ddsrt_threadattr_t attr;
  ddsrt_threadattr_init (&attr);
  ddsrt_atomic_st32 (&bridge->stop, 0);
  (void) dds_waitset_set_trigger (bridge->waitset, false);
  const dds_return_t rc = ddsrt_thread_create (&bridge->thread, "bridge", &attr, bridge_thread, bridge);
  bridge->running = (rc == DDS_RETCODE_OK);
  return rc;
}

void dds__router_bridge_stop (struct dds__router_bridge *bridge)
{
  if (!bridge->running)
    return;
  ddsrt_atomic_st32 (&bridge->stop, 1);
  (void) dds_waitset_set_trigger (bridge->waitset, true);
  (void) ddsrt_thread_join (bridge->thread, NULL);
  bridge->running = false;
}

void dds__router_bridge_free (struct dds__router_bridge *bridge)
{
  dds__router_bridge_stop (bridge);
  ddsrt_hh_enum (bridge->mirrors, mirror_free, bridge);
  ddsrt_hh_free (bridge->mirrors);
  const dds_entity_t entities[] = { bridge->waitset, bridge->reader, bridge->publications, bridge->target_topic, bridge->source_topic };
  for (size_t i = 0; i < sizeof (entities) / sizeof (entities[0]); i++)
    if (entities[i] > 0)
      (void) dds_delete (entities[i]);
  ddsrt_free (bridge->topic_name);
  ddsrt_free (bridge);
}

void dds__router_bridge_get_stats (struct dds__router_bridge *bridge, struct dds__router_bridge_stats *stats)
{
  dds__router_reader_cache_get_stats (bridge->cache, &stats->input);
  stats->mirrors = ddsrt_atomic_ld32 (&bridge->n_mirrors);
  stats->forwarded = ddsrt_atomic_ld64 (&bridge->forwarded);
  stats->no_mirror = ddsrt_atomic_ld64 (&bridge->no_mirror);
  stats->no_identity = ddsrt_atomic_ld64 (&bridge->no_identity);
  stats->no_payload = ddsrt_atomic_ld64 (&bridge->no_payload);
  stats->write_failed = ddsrt_atomic_ld64 (&bridge->write_failed);
}
