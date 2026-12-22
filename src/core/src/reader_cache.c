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

#include "dds/ddsi/ddsi_rhc.h"
#include "dds/ddsi/ddsi_serdata.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/time.h"

#include "dds__router_reader_cache.h"

struct node {
  struct node *next;
  struct dds__router_event event;
#ifdef DDS_HAS_LIFESPAN
  ddsrt_mtime_t lifespan_exp;
#endif
};

struct reader_cache {
  struct dds_rhc common;
  struct dds_reader *reader; /* set before any data arrives, constant from then on */
  uint32_t max_samples;
  enum dds__router_overflow overflow;

  ddsrt_mutex_t lock; /* protects everything below */
  struct node *first;
  struct node **last_next; /* where to append a node */
  struct dds__router_reader_cache_stats stats;
};

static struct node *node_new (const struct ddsi_writer_info *wrinfo, struct ddsi_serdata *serdata)
{
  struct node *n = ddsrt_malloc (sizeof (*n));
  n->next = NULL;
  n->event.serdata = serdata;
  n->event.writer_guid = wrinfo->guid;
  n->event.writer_handle = wrinfo->iid;
  n->event.autodispose = wrinfo->auto_dispose;
#ifdef DDS_HAS_LIFESPAN
  n->lifespan_exp = wrinfo->lifespan_exp;
#endif
  return n;
}

static void node_free (struct node *n)
{
  if (n->event.serdata)
    ddsi_serdata_unref (n->event.serdata);
  ddsrt_free (n);
}

static bool node_expired (const struct node *n, ddsrt_mtime_t tnow)
{
#ifdef DDS_HAS_LIFESPAN
  return n->event.serdata != NULL && n->lifespan_exp.v <= tnow.v;
#else
  (void) n; (void) tnow;
  return false;
#endif
}

static void append_locked (struct reader_cache *rc, struct node *n)
{
  *rc->last_next = n;
  rc->last_next = &n->next;
  if (n->event.serdata)
    rc->stats.samples++;
}

/* Removes the node that *pn points to */
static struct node *remove_locked (struct reader_cache *rc, struct node **pn)
{
  struct node *n = *pn;
  *pn = n->next;
  if (rc->last_next == &n->next)
    rc->last_next = pn;
  if (n->event.serdata)
    rc->stats.samples--;
  return n;
}

static struct node *remove_oldest_sample_locked (struct reader_cache *rc)
{
  assert (rc->stats.samples > 0);
  struct node **pn = &rc->first;
  while ((*pn)->event.serdata == NULL)
    pn = &(*pn)->next;
  return remove_locked (rc, pn);
}

static bool reader_cache_store (struct ddsi_rhc *rhc, const struct ddsi_writer_info *wrinfo, struct ddsi_serdata *sample, struct ddsi_tkmap_instance *tk)
{
  struct reader_cache *rc = (struct reader_cache *) rhc;
  struct node *n = node_new (wrinfo, ddsi_serdata_ref (sample)), *dropped = NULL;
  /* No reference to the instance is kept, so Cyclone can forget about it. The sample itself has
     what is needed for identifying the instance. */
  (void) tk;
  ddsrt_mutex_lock (&rc->lock);
  rc->stats.received++;
  if (rc->stats.samples == rc->max_samples)
  {
    rc->stats.dropped++;
    dropped = (rc->overflow == DDS__ROUTER_OVERFLOW_DROP_OLDEST) ? remove_oldest_sample_locked (rc) : n;
  }
  if (dropped != n)
    append_locked (rc, n);
  ddsrt_mutex_unlock (&rc->lock);

  if (dropped != n)
    dds_reader_data_available_cb (rc->reader);
  if (dropped)
    node_free (dropped);
  return true;
}

static void reader_cache_unregister_wr (struct ddsi_rhc *rhc, const struct ddsi_writer_info *wrinfo)
{
  struct reader_cache *rc = (struct reader_cache *) rhc;
  struct node *n = node_new (wrinfo, NULL);
  ddsrt_mutex_lock (&rc->lock);
  append_locked (rc, n);
  ddsrt_mutex_unlock (&rc->lock);
  dds_reader_data_available_cb (rc->reader);
}

static void reader_cache_relinquish_ownership (struct ddsi_rhc *rhc, const uint64_t wr_iid)
{
  /* Exclusive ownership is up to the final readers: all writers are forwarded */
  (void) rhc; (void) wr_iid;
}

static void reader_cache_free (struct ddsi_rhc *rhc)
{
  struct reader_cache *rc = (struct reader_cache *) rhc;
  struct node *n;
  while ((n = rc->first) != NULL)
  {
    rc->first = n->next;
    node_free (n);
  }
  ddsrt_mutex_destroy (&rc->lock);
  ddsrt_free (rc);
}

static void reader_cache_get_state (const struct ddsi_rhc *rhc, struct ddsi_rhc_state *st)
{
  /* It has no concept of instances */
  struct reader_cache *rc = (struct reader_cache *) rhc;
  memset (st, 0, sizeof (*st));
  ddsrt_mutex_lock (&rc->lock);
  st->n_vsamples = rc->stats.samples;
  ddsrt_mutex_unlock (&rc->lock);
}

static int32_t reader_cache_read_take (struct dds_rhc *rhc, int32_t max_samples, uint32_t mask, dds_instance_handle_t handle, struct dds_readcond *cond, dds_read_with_collector_fn_t collect_sample, void *collect_sample_arg, bool next_instance)
{
  (void) rhc; (void) max_samples; (void) mask; (void) handle; (void) cond; (void) collect_sample; (void) collect_sample_arg; (void) next_instance;
  return DDS_RETCODE_UNSUPPORTED;
}

static bool reader_cache_add_readcondition (struct dds_rhc *rhc, struct dds_readcond *cond)
{
  (void) rhc; (void) cond;
  return false;
}

static void reader_cache_remove_readcondition (struct dds_rhc *rhc, struct dds_readcond *cond)
{
  (void) rhc; (void) cond;
}

static dds_return_t reader_cache_associate (struct dds_rhc *rhc, struct dds_reader *reader)
{
  struct reader_cache *rc = (struct reader_cache *) rhc;
  rc->reader = reader;
  return DDS_RETCODE_OK;
}

static const struct dds_rhc_ops reader_cache_ops = {
  .rhc_ops = {
    .store = reader_cache_store,
    .unregister_wr = reader_cache_unregister_wr,
    .relinquish_ownership = reader_cache_relinquish_ownership,
    .free = reader_cache_free,
    .get_state = reader_cache_get_state
  },
  .peek = reader_cache_read_take,
  .read = reader_cache_read_take,
  .take = reader_cache_read_take,
  .add_readcondition = reader_cache_add_readcondition,
  .remove_readcondition = reader_cache_remove_readcondition,
  .associate = reader_cache_associate
};

struct dds_rhc *dds__router_reader_cache_new (uint32_t max_samples, enum dds__router_overflow overflow)
{
  assert (max_samples > 0);
  struct reader_cache *rc = ddsrt_malloc (sizeof (*rc));
  memset (rc, 0, sizeof (*rc));
  rc->common.common.ops = &reader_cache_ops;
  rc->max_samples = max_samples;
  rc->overflow = overflow;
  rc->last_next = &rc->first;
  ddsrt_mutex_init (&rc->lock);
  return &rc->common;
}

uint32_t dds__router_reader_cache_take (struct dds_rhc *rhc, struct dds__router_event *events, uint32_t max)
{
  assert (rhc->common.ops == &reader_cache_ops);
  struct reader_cache *rc = (struct reader_cache *) rhc;
  const ddsrt_mtime_t tnow = ddsrt_time_monotonic ();
  struct node *taken = NULL, **taken_next = &taken;
  uint32_t n = 0;
  ddsrt_mutex_lock (&rc->lock);
  while (n < max && rc->first != NULL)
  {
    struct node *node = remove_locked (rc, &rc->first);
    if (node_expired (node, tnow))
      rc->stats.expired++;
    else
    {
      events[n++] = node->event;
      node->event.serdata = NULL; /* reference is now the caller's */
    }
    node->next = NULL;
    *taken_next = node;
    taken_next = &node->next;
  }
  ddsrt_mutex_unlock (&rc->lock);
  while (taken != NULL)
  {
    struct node *node = taken;
    taken = node->next;
    node_free (node);
  }
  return n;
}

void dds__router_reader_cache_get_stats (struct dds_rhc *rhc, struct dds__router_reader_cache_stats *stats)
{
  assert (rhc->common.ops == &reader_cache_ops);
  struct reader_cache *rc = (struct reader_cache *) rhc;
  ddsrt_mutex_lock (&rc->lock);
  *stats = rc->stats;
  ddsrt_mutex_unlock (&rc->lock);
}
