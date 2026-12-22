// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <string.h>

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/hopscotch.h"
#include "dds/ddsrt/mh3.h"

#include "std_processors.h"

/* <Latest name="status" period="1s">
     <Input domains="robot1,robot2" topic="status"/>
     <Output domain="cloud"/>
   </Latest>

   Forwards at most one sample for each instance in each period, the latest one. So unlike when simply
   dropping some of the samples the last value always arrives. Disposing and unregistering an instance is
   forwarded immediately. Samples of which the instance is unknown are forwarded immediately as well. */

struct latest {
  dds_router_processor_t *processor;
  struct ddsrt_hh *pending;
};

/* The latest sample of an instance that wasn't forwarded yet. The source domain and topic are part of the
   key, because an input can have multiple of them. */
struct pending {
  dds_router_instance_t instance;
  dds_router_sample_t *sample;
};

static uint32_t pending_hash (const void *va)
{
  const struct pending *a = va;
  return ddsrt_mh3 (&a->instance, sizeof (a->instance), 0);
}

static bool pending_equals (const void *va, const void *vb)
{
  const struct pending *a = va, *b = vb;
  return memcmp (&a->instance, &b->instance, sizeof (a->instance)) == 0 &&
    strcmp (dds_router_sample_source_topic (a->sample), dds_router_sample_source_topic (b->sample)) == 0 &&
    strcmp (dds_router_sample_source_domain (a->sample), dds_router_sample_source_domain (b->sample)) == 0;
}

static dds_return_t latest_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_return_t rc;
  dds_duration_t period = 0;
  if ((rc = dds_router_params_check (params, "name period", "Input Output")) != DDS_RETCODE_OK ||
      (rc = dds_router_params_duration (params, "period", &period)) != DDS_RETCODE_OK)
    return rc;
  if (period <= 0 || period == DDS_INFINITY)
    return dds_router_params_error (params, "requires an attribute \"period\" that is greater than 0 and not \"inf\"");
  if (dds_router_processor_output (processor, 0) == NULL)
    return dds_router_params_error (params, "requires at least one \"Output\"");
  if ((rc = dds_router_processor_set_timer (processor, period)) != DDS_RETCODE_OK)
    return rc;
  struct latest *l = ddsrt_malloc (sizeof (*l));
  l->processor = processor;
  l->pending = ddsrt_hh_new (1, pending_hash, pending_equals);
  *state = l;
  return DDS_RETCODE_OK;
}

static void forward (const struct latest *l, const dds_router_sample_t *sample)
{
  dds_router_output_t *output;
  for (uint32_t i = 0; (output = dds_router_processor_output (l->processor, i)) != NULL; i++)
    (void) dds_router_output_forward (output, sample);
}

static void remove_pending (struct latest *l, struct pending *p, bool do_forward)
{
  ddsrt_hh_remove_present (l->pending, p);
  if (do_forward)
    forward (l, p->sample);
  dds_router_sample_free (p->sample);
  ddsrt_free (p);
}

/* Forwards those of a source writer, or all if it is 0 */
static void flush (struct latest *l, dds_instance_handle_t writer)
{
  struct ddsrt_hh_iter it;
  for (struct pending *p = ddsrt_hh_iter_first (l->pending, &it); p != NULL; p = ddsrt_hh_iter_next (&it))
    if (writer == 0 || dds_router_sample_source_writer (p->sample) == writer)
      remove_pending (l, p, true);
}

static void latest_on_sample (void *state, const dds_router_input_t *input, dds_router_sample_t *sample)
{
  struct latest *l = state;
  struct pending template = { .sample = sample };
  (void) input;
  if (dds_router_sample_instance (sample, &template.instance) != DDS_RETCODE_OK)
  {
    forward (l, sample);
    return;
  }
  struct pending *p = ddsrt_hh_lookup (l->pending, &template);
  const uint32_t status = dds_router_sample_status (sample);
  if (status == DDS_ROUTER_STATUS_DATA)
  {
    dds_router_sample_t *copy = dds_router_sample_copy (sample);
    if (p != NULL)
    {
      dds_router_sample_free (p->sample);
      p->sample = copy;
    }
    else
    {
      p = ddsrt_malloc (sizeof (*p));
      p->instance = template.instance;
      p->sample = copy;
      ddsrt_hh_add_absent (l->pending, p);
    }
    return;
  }
  /* Unregistering doesn't invalidate the last value, neither that of this writer nor that of another one */
  if (p != NULL)
    remove_pending (l, p, true);
  forward (l, sample);
}

static void latest_on_source_lost (void *state, const dds_router_input_t *input, dds_instance_handle_t writer)
{
  (void) input;
  flush (state, writer);
}

static void latest_on_timer (void *state)
{
  flush (state, 0);
}

static void latest_destroy (void *state)
{
  /* nothing is pending anymore: destroying it is preceded by all source writers being lost */
  struct latest *l = state;
  ddsrt_hh_free (l->pending);
  ddsrt_free (l);
}

const dds_router_processor_ops_t latest_ops = {
  .create = latest_create,
  .destroy = latest_destroy,
  .on_sample = latest_on_sample,
  .on_source_lost = latest_on_source_lost,
  .on_timer = latest_on_timer
};
