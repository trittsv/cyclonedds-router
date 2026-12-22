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

#include "dds/ddsrt/atomics.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/threads.h"

#include "dds__router_edge.h"

struct bridge_node {
  struct bridge_node *next;
  struct dds__router_bridge *bridge;
  bool active;        /* possibly has something to forward */
  bool check_matched; /* matching writers possibly changed */
  bool unused;        /* no source writers left, only valid during cleanup */
};

struct handles {
  uint32_t n;
  uint32_t size;
  dds_instance_handle_t *hs;
};

struct new_publications {
  struct handles *alive;
  bool any_deleted;
};

struct dds__router_edge {
  struct dds__router_edge_config config;
  dds_guid_t own_guid; /* of the source participant */
  dds_entity_t publications; /* reader for DCPSPublication */
  /* Unread publications. Waiting for the DATA_AVAILABLE status of the reader instead doesn't work:
     Cyclone resets that whenever anything is read, even if it is for looking up another writer. */
  dds_entity_t new_publications;
  dds_entity_t waitset;

  bool running;
  ddsrt_thread_t thread;
  ddsrt_atomic_uint32_t stop;

  /* only used by the thread while it is running */
  bool check_new; /* there are new publications */
  bool cleanup;   /* publications or bridges may no longer be needed */
  dds_time_t next_timer;

  /* The list is only changed by the thread, which therefore only needs the lock for doing that */
  ddsrt_mutex_t lock;
  struct bridge_node *bridges;
  uint32_t n_bridges;
  struct dds__router_bridge_stats retired; /* total for the bridges that no longer exist */
};

static void add_stats (struct dds__router_bridge_stats *total, const struct dds__router_bridge_stats *s)
{
  total->input.samples += s->input.samples;
  total->input.received += s->input.received;
  total->input.dropped += s->input.dropped;
  total->input.expired += s->input.expired;
  total->mirrors += s->mirrors;
  total->forwarded += s->forwarded;
  total->ignored += s->ignored;
  total->filtered += s->filtered;
  total->no_mirror += s->no_mirror;
  total->no_identity += s->no_identity;
  total->no_payload += s->no_payload;
  total->write_failed += s->write_failed;
}

/*** publications ***/

#define NOT_ALIVE_STATE (DDS_ANY_SAMPLE_STATE | DDS_ANY_VIEW_STATE | DDS_NOT_ALIVE_DISPOSED_INSTANCE_STATE | DDS_NOT_ALIVE_NO_WRITERS_INSTANCE_STATE)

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

static dds_return_t collect_new (void *varg, const dds_sample_info_t *si, const struct ddsi_sertype *st, struct ddsi_serdata *sd)
{
  struct new_publications *arg = varg;
  if (si->instance_state == DDS_ALIVE_INSTANCE_STATE)
    return collect_handle (arg->alive, si, st, sd);
  arg->any_deleted = true;
  return DDS_RETCODE_OK;
}

/* Gets the new ones and returns whether any were deleted. Only this marks them as read, everything
   else must peek: else a new one could be missed. */
static bool read_new_publications (const struct dds__router_edge *e, struct handles *alive)
{
  struct new_publications arg = { .alive = alive, .any_deleted = false };
  alive->n = 0;
  (void) dds_read_with_collector (e->new_publications, INT32_MAX, DDS_HANDLE_NIL, 0, collect_new, &arg);
  return arg.any_deleted;
}

static void peek_publications (const struct dds__router_edge *e, struct handles *handles, uint32_t mask)
{
  handles->n = 0;
  (void) dds_peek_with_collector (e->publications, INT32_MAX, DDS_HANDLE_NIL, mask, collect_handle, handles);
}

static void forget_publication (const struct dds__router_edge *e, dds_instance_handle_t writer)
{
  /* does nothing if it reappeared in the meantime */
  (void) dds_take_with_collector (e->publications, INT32_MAX, writer, NOT_ALIVE_STATE, collect_nothing, NULL);
}

/* Whether data of the writer is to be forwarded. The mirrors for data from other domains are not:
   the readers ignore them as well. */
static bool is_accepted (const struct dds__router_edge *e, const dds_builtintopic_endpoint_t *writer)
{
  return memcmp (&writer->participant_key, &e->own_guid, sizeof (e->own_guid)) != 0 &&
    e->config.accept_topic (e->config.accept_topic_arg, writer->topic_name);
}

/*** bridges ***/

static void add_bridge (struct dds__router_edge *e, const struct dds__router_writer_group *group)
{
  const struct dds__router_bridge_config config = {
    .source = e->config.source,
    .target = e->config.target,
    .publications = e->publications,
    .group = group,
    .pipeline = e->config.pipeline,
    .no_keyhash = e->config.no_keyhash,
    .max_samples = e->config.max_samples,
    .overflow = e->config.overflow
  };
  struct dds__router_bridge *bridge;
  dds_return_t rc = dds__router_bridge_new (&bridge, &config);
  if (rc != DDS_RETCODE_OK)
  {
    DDS_ERROR ("%s: can't forward topic %s: %s\n", e->config.name, group->topic_name, dds_strretcode (rc));
    return;
  }
  DDS_INFO ("%s: forwarding topic %s, type %s\n", e->config.name, group->topic_name, group->type_name);
  struct bridge_node *bn = ddsrt_malloc (sizeof (*bn));
  bn->bridge = bridge;
  bn->active = true;
  bn->check_matched = true;
  bn->unused = false;
  if ((rc = dds_waitset_attach (e->waitset, dds__router_bridge_reader (bridge), (dds_attach_t) bn)) != DDS_RETCODE_OK)
  {
    DDS_ERROR ("%s: can't forward topic %s: %s\n", e->config.name, group->topic_name, dds_strretcode (rc));
    dds__router_bridge_free (bridge);
    ddsrt_free (bn);
    return;
  }
  ddsrt_mutex_lock (&e->lock);
  bn->next = e->bridges;
  e->bridges = bn;
  e->n_bridges++;
  ddsrt_mutex_unlock (&e->lock);
}

static void remove_bridge (struct dds__router_edge *e, struct bridge_node **pbn)
{
  struct bridge_node *bn = *pbn;
  DDS_INFO ("%s: no longer forwarding topic %s, type %s\n", e->config.name, dds__router_bridge_group (bn->bridge)->topic_name, dds__router_bridge_group (bn->bridge)->type_name);
  struct dds__router_bridge_stats stats;
  (void) dds_waitset_detach (e->waitset, dds__router_bridge_reader (bn->bridge));
  ddsrt_mutex_lock (&e->lock);
  dds__router_bridge_get_stats (bn->bridge, &stats);
  /* only the totals are of interest */
  stats.input.samples = 0;
  stats.mirrors = 0;
  add_stats (&e->retired, &stats);
  *pbn = bn->next;
  e->n_bridges--;
  ddsrt_mutex_unlock (&e->lock);
  dds__router_bridge_free (bn->bridge);
  ddsrt_free (bn);
}

static void require_bridge (struct dds__router_edge *e, dds_instance_handle_t writer)
{
  dds_builtintopic_endpoint_t *ep = dds__router_get_publication (e->publications, writer);
  if (ep == NULL)
    return;
  if (is_accepted (e, ep))
  {
    struct dds__router_writer_group group;
    dds__router_writer_group_init (&group, ep);
    const struct bridge_node *bn = e->bridges;
    while (bn != NULL && !dds__router_writer_group_equal (dds__router_bridge_group (bn->bridge), &group))
      bn = bn->next;
    if (bn == NULL)
      add_bridge (e, &group);
    dds__router_writer_group_fini (&group);
  }
  dds_builtintopic_free_endpoint (ep);
}

/*** thread ***/

static void check_matched_for_topic (struct dds__router_edge *e, dds_instance_handle_t writer)
{
  dds_builtintopic_endpoint_t *ep = dds__router_get_publication (e->publications, writer);
  if (ep == NULL)
    return;
  for (struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
    if (strcmp (dds__router_bridge_group (bn->bridge)->topic_name, ep->topic_name) == 0)
      bn->check_matched = true;
  dds_builtintopic_free_endpoint (ep);
}

/* A deleted source writer is still needed for as long as there may be data in one of the bridges */
static bool is_needed (struct dds__router_edge *e, dds_instance_handle_t writer)
{
  dds_builtintopic_endpoint_t *ep = dds__router_get_publication (e->publications, writer);
  if (ep == NULL)
    return false;
  bool needed = false;
  for (const struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
  {
    if (strcmp (dds__router_bridge_group (bn->bridge)->topic_name, ep->topic_name) != 0)
      continue;
    if (dds__router_bridge_is_matched (bn->bridge, writer))
      needed = true;
    else if (bn->active)
      needed = e->cleanup = true; /* try again once the remaining data has been forwarded */
  }
  dds_builtintopic_free_endpoint (ep);
  return needed;
}

/* A bridge can be removed if it has no source writers and there is no publication for which it would
   be created. All writers that have data in the bridge have a publication: Cyclone writes it before
   matching the writer, and it is only forgotten once all data has been forwarded. */
static void remove_unused_bridges (struct dds__router_edge *e, struct handles *handles)
{
  bool any = false;
  for (struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
  {
    bn->unused = !bn->active && dds__router_bridge_cleanup (bn->bridge);
    if (bn->active)
      e->cleanup = true;
    else if (bn->unused)
      any = true;
  }
  if (!any)
    return;

  peek_publications (e, handles, DDS_ANY_STATE);
  for (uint32_t i = 0; i < handles->n; i++)
  {
    dds_builtintopic_endpoint_t *ep = dds__router_get_publication (e->publications, handles->hs[i]);
    if (ep == NULL)
      continue;
    if (is_accepted (e, ep))
    {
      struct dds__router_writer_group group;
      dds__router_writer_group_init (&group, ep);
      for (struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
        if (bn->unused && dds__router_writer_group_equal (dds__router_bridge_group (bn->bridge), &group))
          bn->unused = false;
      dds__router_writer_group_fini (&group);
    }
    dds_builtintopic_free_endpoint (ep);
  }

  struct bridge_node **pbn = &e->bridges;
  while (*pbn != NULL)
  {
    if ((*pbn)->unused)
      remove_bridge (e, pbn);
    else
      pbn = &(*pbn)->next;
  }
}

static void process (struct dds__router_edge *e, struct handles *handles)
{
  if (e->check_new)
  {
    e->check_new = false;
    if (read_new_publications (e, handles))
      e->cleanup = true;
    for (uint32_t i = 0; i < handles->n; i++)
      require_bridge (e, handles->hs[i]);
  }
  const bool cleanup = e->cleanup;
  e->cleanup = false;

  /* The order matters: a source writer that is deleted and then found not to match any reader
     (anymore) has all its data in the caches. So once that is forwarded it is no longer needed. */
  handles->n = 0;
  if (cleanup)
  {
    peek_publications (e, handles, NOT_ALIVE_STATE);
    for (uint32_t i = 0; i < handles->n; i++)
      check_matched_for_topic (e, handles->hs[i]);
  }

  for (struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
  {
    if (bn->check_matched)
    {
      dds__router_bridge_update_matched (bn->bridge);
      bn->check_matched = false;
      bn->active = true;
    }
    if (bn->active)
    {
      bn->active = !dds__router_bridge_forward (bn->bridge);
      /* there may be new mirrors */
      const dds_time_t t = dds__router_bridge_handle_timers (bn->bridge, dds_time ());
      if (t < e->next_timer)
        e->next_timer = t;
    }
  }

  if (cleanup)
  {
    for (uint32_t i = 0; i < handles->n; i++)
      if (!is_needed (e, handles->hs[i]))
        forget_publication (e, handles->hs[i]);
    remove_unused_bridges (e, handles);
  }
}

static bool has_work (const struct dds__router_edge *e)
{
  if (e->cleanup)
    return true;
  for (const struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
    if (bn->active || bn->check_matched)
      return true;
  return false;
}

static uint32_t edge_thread (void *varg)
{
  struct dds__router_edge *e = varg;
  struct handles handles = { 0, 0, NULL };
  dds_attach_t *triggered = NULL;
  uint32_t n_triggered = 0;
  while (!ddsrt_atomic_ld32 (&e->stop))
  {
    if (n_triggered < e->n_bridges + 2)
    {
      n_triggered = 2 * e->n_bridges + 2;
      triggered = ddsrt_realloc (triggered, n_triggered * sizeof (*triggered));
    }
    const dds_return_t n = dds_waitset_wait_until (e->waitset, triggered, n_triggered, has_work (e) ? 0 : e->next_timer);
    for (dds_return_t i = 0; i < n; i++)
    {
      if (triggered[i] == (dds_attach_t) e)
        continue; /* stopping */
      if (triggered[i] == (dds_attach_t) &e->new_publications)
      {
        e->check_new = true;
        continue;
      }
      /* Statuses must be reset before looking at what changed */
      struct bridge_node *bn = (struct bridge_node *) triggered[i];
      uint32_t status = 0;
      (void) dds_take_status (dds__router_bridge_reader (bn->bridge), &status, DDS_DATA_AVAILABLE_STATUS | DDS_SUBSCRIPTION_MATCHED_STATUS);
      bn->active = true;
      if (status & DDS_SUBSCRIPTION_MATCHED_STATUS)
        bn->check_matched = e->cleanup = true;
    }

    process (e, &handles);

    const dds_time_t tnow = dds_time ();
    if (tnow >= e->next_timer)
    {
      e->next_timer = DDS_NEVER;
      for (struct bridge_node *bn = e->bridges; bn != NULL; bn = bn->next)
      {
        const dds_time_t t = dds__router_bridge_handle_timers (bn->bridge, tnow);
        if (t < e->next_timer)
          e->next_timer = t;
      }
    }
  }
  ddsrt_free (triggered);
  ddsrt_free (handles.hs);
  return 0;
}

/*** interface ***/

static dds_return_t create_entities (struct dds__router_edge *e)
{
  dds_return_t rc;
  if ((rc = dds_get_guid (e->config.source, &e->own_guid)) < 0)
    return rc;
  if ((e->publications = dds_create_reader (e->config.source, DDS_BUILTIN_TOPIC_DCPSPUBLICATION, NULL, NULL)) < 0)
    return e->publications;
  if ((e->waitset = dds_create_waitset (DDS_CYCLONEDDS_HANDLE)) < 0)
    return e->waitset;
  if ((e->new_publications = dds_create_readcondition (e->publications, DDS_NOT_READ_SAMPLE_STATE | DDS_ANY_VIEW_STATE | DDS_ANY_INSTANCE_STATE)) < 0)
    return e->new_publications;
  if ((rc = dds_waitset_attach (e->waitset, e->new_publications, (dds_attach_t) &e->new_publications)) < 0 ||
      (rc = dds_waitset_attach (e->waitset, e->waitset, (dds_attach_t) e)) < 0)
    return rc;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_edge_new (struct dds__router_edge **edge, const struct dds__router_edge_config *config)
{
  struct dds__router_edge *e = ddsrt_malloc (sizeof (*e));
  memset (e, 0, sizeof (*e));
  e->config = *config;
  e->next_timer = DDS_NEVER;
  ddsrt_mutex_init (&e->lock);
  const dds_return_t rc = create_entities (e);
  if (rc != DDS_RETCODE_OK)
  {
    dds__router_edge_free (e);
    return rc;
  }
  *edge = e;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_edge_start (struct dds__router_edge *edge)
{
  assert (!edge->running);
  ddsrt_threadattr_t attr;
  ddsrt_threadattr_init (&attr);
  ddsrt_atomic_st32 (&edge->stop, 0);
  (void) dds_waitset_set_trigger (edge->waitset, false);
  const dds_return_t rc = ddsrt_thread_create (&edge->thread, "edge", &attr, edge_thread, edge);
  edge->running = (rc == DDS_RETCODE_OK);
  return rc;
}

void dds__router_edge_stop (struct dds__router_edge *edge)
{
  if (!edge->running)
    return;
  ddsrt_atomic_st32 (&edge->stop, 1);
  (void) dds_waitset_set_trigger (edge->waitset, true);
  (void) ddsrt_thread_join (edge->thread, NULL);
  edge->running = false;
}

void dds__router_edge_free (struct dds__router_edge *edge)
{
  dds__router_edge_stop (edge);
  while (edge->bridges)
    remove_bridge (edge, &edge->bridges);
  if (edge->waitset > 0)
    (void) dds_delete (edge->waitset);
  if (edge->publications > 0)
    (void) dds_delete (edge->publications);
  ddsrt_mutex_destroy (&edge->lock);
  ddsrt_free (edge);
}

void dds__router_edge_get_stats (struct dds__router_edge *edge, struct dds__router_edge_stats *stats)
{
  ddsrt_mutex_lock (&edge->lock);
  stats->bridges = edge->n_bridges;
  stats->total = edge->retired;
  for (const struct bridge_node *bn = edge->bridges; bn != NULL; bn = bn->next)
  {
    struct dds__router_bridge_stats s;
    dds__router_bridge_get_stats (bn->bridge, &s);
    add_stats (&stats->total, &s);
  }
  ddsrt_mutex_unlock (&edge->lock);
}
