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
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/threads.h"

#include "dds__router_edge.h"
#include "dds__router_pipeline.h"
#include "dds__router_processor.h"
#include "dds__router_sertype.h"
#include "dds__router_writer.h"

struct dds_router_input {
  struct dds_router_processor *processor;
  const struct dds__router_config_input *config;
  struct dds__router_sink sink;
  char *edge_name;
  uint32_t n_edges;
  struct dds__router_edge **edges; /* one for each domain */
};

/* Forwards the samples of a source writer to an output */
struct output_writer {
  struct dds__router_source *source; /* key */
  struct dds__router_writer w;
  dds_return_t error; /* why there is no writer, DDS_RETCODE_OK if it is because of a transform */
};

struct dds_router_output {
  struct dds_router_processor *processor;
  const struct dds__router_config_output *config;
  struct dds__router_domain_info domain;
  dds_entity_t participant; /* 0 if only validating */
  struct dds__router_pipeline *pipeline;
  struct ddsrt_hh *writers;
  /* for data of the processor itself */
  const dds_topic_descriptor_t *desc; /* NULL if there is none */
  dds_entity_t topic;
  dds_entity_t writer; /* 0 if a transform doesn't want it */
};

struct dds_router_processor {
  struct dds__router_processor_config config;
  const struct dds_router_processor_ops *ops;
  void *state;
  bool created;
  struct dds__router_types types;
  uint32_t n_inputs;
  struct dds_router_input *inputs;
  uint32_t n_outputs;
  struct dds_router_output *outputs;

  ddsrt_mutex_t lock; /* held while calling the plugin */
  bool running;
  ddsrt_thread_t thread;
  dds_duration_t period; /* DDS_INFINITY if there is no timer */
  dds_time_t t_timer;
  dds_time_t t_liveliness; /* when to assert the liveliness of a writer */

  /* What the thread has to do. The other lock can't be used for this: threads of the plugin may hold a lock
     that the plugin also needs while the router calls it. */
  ddsrt_mutex_t signal_lock;
  ddsrt_cond_wctime_t signal_cond;
  uint32_t signals;
};

#define SIGNAL_CHECK (1u << 0) /* one of the times changed */
#define SIGNAL_WAKE  (1u << 1)
#define SIGNAL_STOP  (1u << 2)

static void signal_thread (struct dds_router_processor *p, uint32_t signal)
{
  ddsrt_mutex_lock (&p->signal_lock);
  p->signals |= signal;
  ddsrt_cond_wctime_signal (&p->signal_cond);
  ddsrt_mutex_unlock (&p->signal_lock);
}

/* Returns the signals since the last time, 0 if there are none until then */
static uint32_t wait_for_signal (struct dds_router_processor *p, dds_time_t until)
{
  const ddsrt_wctime_t t = { until };
  ddsrt_mutex_lock (&p->signal_lock);
  while (p->signals == 0 && ddsrt_cond_wctime_waituntil (&p->signal_cond, &p->signal_lock, t))
    ;
  const uint32_t signals = p->signals;
  p->signals = 0;
  ddsrt_mutex_unlock (&p->signal_lock);
  return signals;
}

static dds_time_t min_time (dds_time_t a, dds_time_t b)
{
  return a < b ? a : b;
}

/*** outputs ***/

static uint32_t output_writer_hash (const void *va)
{
  const struct output_writer *a = va;
  return (uint32_t) ((a->source->writer * UINT64_C (0x9e3779b97f4a7c15)) >> 32);
}

static bool output_writer_equals (const void *va, const void *vb)
{
  const struct output_writer *a = va, *b = vb;
  return a->source == b->source;
}

/* Determines the topic and QoS, returns NULL if a transform doesn't want the writer. The result is to be
   freed with ddsrt_free. */
static char *output_apply_transforms (const struct dds_router_output *output, const struct dds__router_domain_info *source_domain, const char *source_topic, const char *type_name, dds_qos_t *qos)
{
  struct dds_router_endpoint endpoint = {
    .source_topic = source_topic, .type_name = type_name, .type = NULL, .qos = qos,
    .topic = output->config->topic ? dds__router_expand_route (output->config->topic, source_domain, &output->domain) : ddsrt_strdup (source_topic)
  };
  dds__router_pipeline_set_source (output->pipeline, source_domain);
  if (dds__router_pipeline_endpoint (output->pipeline, &endpoint) == DDS_ROUTER_PASS)
    return endpoint.topic;
  ddsrt_free (endpoint.topic);
  return NULL;
}

static void output_writer_create (struct dds_router_output *output, struct output_writer *ow, bool has_identity)
{
  const struct dds__router_source *source = ow->source;
  dds_qos_t *qos = dds_create_qos ();
  (void) dds_copy_qos (qos, source->qos);
  char *topic_name = output_apply_transforms (output, &source->domain, source->topic_name, source->type_name, qos);
  ow->error = DDS_RETCODE_OK;
  if (topic_name)
  {
    const struct dds__router_writer_config config = {
      .target = output->participant, .source_topic = source->topic_name, .topic_name = topic_name, .type_name = source->type_name,
      .has_key = source->has_key, .type = source->type, .has_identity = has_identity, .qos = qos
    };
    ow->error = dds__router_writer_create (&ow->w, &config);
  }
  ddsrt_free (topic_name);
  dds_delete_qos (qos);
  if (ow->w.assert_at < output->processor->t_liveliness)
  {
    output->processor->t_liveliness = ow->w.assert_at;
    signal_thread (output->processor, SIGNAL_CHECK);
  }
}

static void output_writer_free (void *vow, void *varg)
{
  struct output_writer *ow = vow;
  (void) varg;
  dds__router_writer_delete (&ow->w);
  dds__router_source_unref (ow->source);
  ddsrt_free (ow);
}

static struct output_writer *output_writer_lookup (const struct dds_router_output *output, struct dds__router_source *source)
{
  const struct output_writer template = { .source = source };
  return ddsrt_hh_lookup (output->writers, &template);
}

static void output_source_lost (struct dds_router_output *output, struct dds__router_source *source)
{
  struct output_writer *ow = output_writer_lookup (output, source);
  if (ow == NULL)
    return;
  ddsrt_hh_remove_present (output->writers, ow);
  output_writer_free (ow, NULL);
}

static dds_return_t output_init (struct dds_router_output *output, struct dds_router_processor *p, const struct dds__router_config_output *config)
{
  const struct dds__router_config_domain *domain = &p->config.config->domains[config->domain];
  const struct dds_router_params *elem = config->elem;
  output->processor = p;
  output->config = config;
  output->domain = (struct dds__router_domain_info) { .name = domain->name, .id = domain->id };
  output->participant = p->config.participants ? p->config.participants[config->domain] : 0;
  output->writers = ddsrt_hh_new (1, output_writer_hash, output_writer_equals);
  for (uint32_t i = 0; i < elem->n_children; i++)
  {
    /* it isn't possible for data that the processor writes itself */
    const struct dds_router_transform_ops *ops = dds__router_registry_find (p->config.registry, elem->children[i]->name);
    if (ops && (ops->on_sample || (ops->flags & DDS_ROUTER_NEEDS_TYPE)))
      return dds_router_params_error (elem->children[i], "not allowed in an output because it needs the data or type, use it in a route");
  }
  return dds__router_pipeline_new (&output->pipeline, p->config.registry, elem->n_children, elem->children, &output->domain, &output->domain);
}

static void output_fini (struct dds_router_output *output)
{
  if (output->writers)
  {
    ddsrt_hh_enum (output->writers, output_writer_free, NULL);
    ddsrt_hh_free (output->writers);
  }
  if (output->writer > 0)
    (void) dds_delete (output->writer);
  if (output->topic > 0)
    (void) dds_delete (output->topic);
  dds__router_pipeline_free (output->pipeline);
}

/*** inputs ***/

static bool input_accept_topic (void *varg, const char *topic_name)
{
  const struct dds_router_input *input = varg;
  return dds__router_match_pattern (input->config->topic, topic_name);
}

static void input_sample (void *varg, struct dds_router_sample *sample)
{
  const struct dds_router_input *input = varg;
  struct dds_router_processor *p = input->processor;
  if (p->ops->on_sample == NULL)
    return;
  ddsrt_mutex_lock (&p->lock);
  sample->types = &p->types;
  p->ops->on_sample (p->state, input, sample);
  dds__router_sample_free_data (sample);
  ddsrt_mutex_unlock (&p->lock);
}

static void input_source_lost (void *varg, struct dds__router_source *source)
{
  const struct dds_router_input *input = varg;
  struct dds_router_processor *p = input->processor;
  ddsrt_mutex_lock (&p->lock);
  if (p->ops->on_source_lost)
    p->ops->on_source_lost (p->state, input, source->writer);
  source->lost = true;
  for (uint32_t i = 0; i < p->n_outputs; i++)
    output_source_lost (&p->outputs[i], source);
  ddsrt_mutex_unlock (&p->lock);
}

static dds_return_t input_init (struct dds_router_input *input, struct dds_router_processor *p, const struct dds__router_config_input *config)
{
  input->processor = p;
  input->config = config;
  input->sink = (struct dds__router_sink) { .arg = input, .sample = input_sample, .source_lost = input_source_lost };
  if (p->config.participants == NULL)
    return DDS_RETCODE_OK;
  (void) ddsrt_asprintf (&input->edge_name, "%s (input %s)", p->config.processor->name, *config->name ? config->name : config->topic);
  input->edges = ddsrt_calloc (config->domains.n, sizeof (*input->edges));
  for (uint32_t i = 0; i < config->domains.n; i++)
  {
    const uint32_t idx = config->domains.idx[i];
    const struct dds__router_config_domain *domain = &p->config.config->domains[idx];
    const struct dds__router_edge_config edge_config = {
      .name = input->edge_name,
      .source = p->config.participants[idx],
      .source_domain = { .name = domain->name, .id = domain->id },
      .accept_topic = input_accept_topic,
      .accept_topic_arg = input,
      .sink = &input->sink,
      .needs_type = (p->ops->flags & DDS_ROUTER_NEEDS_TYPE) != 0,
      .registry = p->config.registry,
      .type_timeout = p->config.type_timeout,
      .max_samples = config->queue,
      .overflow = config->overflow
    };
    const dds_return_t rc = dds__router_edge_new (&input->edges[i], &edge_config);
    if (rc != DDS_RETCODE_OK)
    {
      DDS_ERROR ("%s: can't be created: %s\n", input->edge_name, dds_strretcode (rc));
      return rc;
    }
    input->n_edges++;
  }
  return DDS_RETCODE_OK;
}

static void input_fini (struct dds_router_input *input)
{
  for (uint32_t i = 0; i < input->n_edges; i++)
    dds__router_edge_free (input->edges[i]);
  ddsrt_free (input->edges);
  ddsrt_free (input->edge_name);
}

/*** timer ***/

static void assert_liveliness (struct dds_router_processor *p, dds_time_t tnow)
{
  p->t_liveliness = DDS_NEVER;
  for (uint32_t i = 0; i < p->n_outputs; i++)
  {
    struct ddsrt_hh_iter it;
    for (struct output_writer *ow = ddsrt_hh_iter_first (p->outputs[i].writers, &it); ow != NULL; ow = ddsrt_hh_iter_next (&it))
      p->t_liveliness = min_time (p->t_liveliness, dds__router_writer_assert_liveliness (&ow->w, tnow));
  }
}

static uint32_t processor_thread (void *varg)
{
  struct dds_router_processor *p = varg;
  uint32_t signals = 0;
  while (!(signals & SIGNAL_STOP))
  {
    ddsrt_mutex_lock (&p->lock);
    if ((signals & SIGNAL_WAKE) && p->ops->on_wake)
      p->ops->on_wake (p->state);
    const dds_time_t tnow = dds_time ();
    if (tnow >= p->t_liveliness)
      assert_liveliness (p, tnow);
    if (tnow >= p->t_timer)
    {
      /* skip those that were missed */
      p->t_timer += ((tnow - p->t_timer) / p->period + 1) * p->period;
      if (p->ops->on_timer)
        p->ops->on_timer (p->state);
    }
    const dds_time_t until = min_time (p->t_timer, p->t_liveliness);
    ddsrt_mutex_unlock (&p->lock);
    signals = wait_for_signal (p, until);
  }
  return 0;
}

/*** creating and freeing ***/

static dds_return_t processor_init (struct dds_router_processor *p)
{
  const struct dds__router_config_processor *config = p->config.processor;
  dds_return_t rc;
  if ((p->ops = dds__router_registry_find_processor (p->config.registry, config->elem->name)) == NULL)
    return dds_router_params_error (config->elem, "unknown processor, is its plugin loaded?");
  p->outputs = ddsrt_calloc (config->n_outputs + 1, sizeof (*p->outputs));
  p->inputs = ddsrt_calloc (config->n_inputs + 1, sizeof (*p->inputs));
  for (uint32_t i = 0; i < config->n_outputs; i++)
  {
    p->n_outputs++;
    if ((rc = output_init (&p->outputs[i], p, &config->outputs[i])) != DDS_RETCODE_OK)
      return rc;
  }
  if (p->ops->create && (rc = p->ops->create (config->elem, p, &p->state)) != DDS_RETCODE_OK)
  {
    (void) dds_router_params_error (config->elem, "can't be created");
    return rc;
  }
  p->created = true;
  for (uint32_t i = 0; i < config->n_inputs; i++)
  {
    p->n_inputs++;
    if ((rc = input_init (&p->inputs[i], p, &config->inputs[i])) != DDS_RETCODE_OK)
      return rc;
  }
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_processor_new (struct dds_router_processor **processor, const struct dds__router_processor_config *config)
{
  struct dds_router_processor *p = ddsrt_calloc (1, sizeof (*p));
  p->config = *config;
  p->period = DDS_INFINITY;
  p->t_timer = p->t_liveliness = DDS_NEVER;
  ddsrt_mutex_init (&p->lock);
  ddsrt_mutex_init (&p->signal_lock);
  ddsrt_cond_wctime_init (&p->signal_cond);
  const dds_return_t rc = processor_init (p);
  if (rc != DDS_RETCODE_OK)
  {
    dds__router_processor_free (p);
    return rc;
  }
  *processor = p;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_processor_start (struct dds_router_processor *processor)
{
  ddsrt_threadattr_t attr;
  dds_return_t rc;
  if (processor->ops->start && (rc = processor->ops->start (processor->state)) != DDS_RETCODE_OK)
  {
    DDS_ERROR ("%s: can't be started: %s\n", processor->config.processor->name, dds_strretcode (rc));
    return rc;
  }
  ddsrt_threadattr_init (&attr);
  if (processor->period != DDS_INFINITY)
    processor->t_timer = dds_time () + processor->period;
  if ((rc = ddsrt_thread_create (&processor->thread, "processor", &attr, processor_thread, processor)) != DDS_RETCODE_OK)
    return rc;
  processor->running = true;
  for (uint32_t i = 0; i < processor->n_inputs; i++)
    for (uint32_t j = 0; j < processor->inputs[i].n_edges; j++)
      if ((rc = dds__router_edge_start (processor->inputs[i].edges[j])) != DDS_RETCODE_OK)
        return rc;
  return DDS_RETCODE_OK;
}

void dds__router_processor_free (struct dds_router_processor *processor)
{
  if (processor == NULL)
    return;
  /* the inputs first: that all sources are lost gives the plugin the opportunity to forward what it
     retained */
  for (uint32_t i = 0; i < processor->n_inputs; i++)
    input_fini (&processor->inputs[i]);
  if (processor->running)
  {
    signal_thread (processor, SIGNAL_STOP);
    (void) ddsrt_thread_join (processor->thread, NULL);
  }
  if (processor->created && processor->ops->destroy)
    processor->ops->destroy (processor->state);
  for (uint32_t i = 0; i < processor->n_outputs; i++)
    output_fini (&processor->outputs[i]);
  dds__router_types_fini (&processor->types);
  ddsrt_free (processor->inputs);
  ddsrt_free (processor->outputs);
  ddsrt_cond_wctime_destroy (&processor->signal_cond);
  ddsrt_mutex_destroy (&processor->signal_lock);
  ddsrt_mutex_destroy (&processor->lock);
  ddsrt_free (processor);
}

/*** public interface ***/

const char *dds_router_input_name (const dds_router_input_t *input)
{
  return input->config->name;
}

dds_router_output_t *dds_router_processor_output (dds_router_processor_t *processor, uint32_t index)
{
  return (index < processor->n_outputs) ? &processor->outputs[index] : NULL;
}

dds_router_output_t *dds_router_processor_find_output (dds_router_processor_t *processor, const char *name)
{
  for (uint32_t i = 0; i < processor->n_outputs; i++)
    if (strcmp (processor->outputs[i].config->name, name) == 0)
      return &processor->outputs[i];
  return NULL;
}

dds_return_t dds_router_processor_set_timer (dds_router_processor_t *processor, dds_duration_t period)
{
  if (period <= 0)
    return DDS_RETCODE_BAD_PARAMETER;
  processor->period = period;
  processor->t_timer = (period == DDS_INFINITY) ? DDS_NEVER : dds_time () + period;
  signal_thread (processor, SIGNAL_CHECK);
  return DDS_RETCODE_OK;
}

void dds_router_processor_wake (dds_router_processor_t *processor)
{
  signal_thread (processor, SIGNAL_WAKE);
}

dds_return_t dds_router_output_forward (dds_router_output_t *output, const dds_router_sample_t *sample)
{
  struct dds__router_source *source = sample->source;
  if (source->lost)
    return DDS_RETCODE_ALREADY_DELETED;
  const bool has_identity = (dds__router_serdata_identity (sample->serdata) != DDS__ROUTER_IDENTITY_NONE);
  struct output_writer *ow = output_writer_lookup (output, source);
  if (ow == NULL)
  {
    ow = ddsrt_malloc (sizeof (*ow));
    ddsrt_atomic_inc32 (&source->refc);
    ow->source = source;
    dds__router_writer_init (&ow->w);
    ddsrt_hh_add_absent (output->writers, ow);
    output_writer_create (output, ow, has_identity);
  }
  else if (ow->w.needs_identity && !has_identity)
  {
    /* only now is it known that this doesn't work */
    dds__router_writer_delete (&ow->w);
    output_writer_create (output, ow, false);
  }
  return ow->w.writer ? dds__router_writer_write (&ow->w, sample->serdata) : ow->error;
}

dds_return_t dds_router_output_set_type (dds_router_output_t *output, const dds_topic_descriptor_t *desc, const dds_qos_t *qos)
{
  if (desc == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (output->desc != NULL || output->processor->created)
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  if (output->config->topic == NULL)
    return dds_router_params_error (output->config->elem, "requires an attribute \"topic\"");
  output->desc = desc;
  if (output->participant == 0)
    return DDS_RETCODE_OK;

  dds_qos_t *new_qos = dds_create_qos ();
  if (qos)
    (void) dds_copy_qos (new_qos, qos);
  dds_return_t rc = DDS_RETCODE_OK;
  char *topic_name = output_apply_transforms (output, &output->domain, output->config->topic, desc->m_typename, new_qos);
  if (topic_name != NULL)
  {
    if ((output->topic = dds_create_topic (output->participant, desc, topic_name, NULL, NULL)) < 0)
      rc = output->topic;
    else if ((output->writer = dds_create_writer (output->participant, output->topic, new_qos, NULL)) < 0)
      rc = output->writer;
    if (rc != DDS_RETCODE_OK)
      DDS_ERROR ("%s: creating a writer for topic %s failed: %s\n", output->processor->config.processor->name, topic_name, dds_strretcode (rc));
  }
  ddsrt_free (topic_name);
  dds_delete_qos (new_qos);
  return rc;
}

dds_return_t dds_router_output_write (dds_router_output_t *output, const void *data, uint32_t status)
{
  const bool dispose = (status & DDS_ROUTER_STATUS_DISPOSE) != 0;
  if (data == NULL || status == 0 || (status & ~(DDS_ROUTER_STATUS_DATA | DDS_ROUTER_STATUS_DISPOSE | DDS_ROUTER_STATUS_UNREGISTER)))
    return DDS_RETCODE_BAD_PARAMETER;
  if (output->desc == NULL)
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  if (output->writer == 0)
    return DDS_RETCODE_OK;
  dds_return_t rc = DDS_RETCODE_OK;
  if (status & DDS_ROUTER_STATUS_DATA)
    rc = dispose ? dds_writedispose (output->writer, data) : dds_write (output->writer, data);
  else if (dispose)
    rc = dds_dispose (output->writer, data);
  if (rc == DDS_RETCODE_OK && (status & DDS_ROUTER_STATUS_UNREGISTER))
    rc = dds_unregister_instance (output->writer, data);
  return rc;
}
