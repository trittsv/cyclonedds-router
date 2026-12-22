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

#include "dds/dds.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/router/router.h"

#include "dds__router_config.h"
#include "dds__router_edge.h"
#include "dds__router_pipeline.h"
#include "dds__router_processor.h"
#include "dds__router_registry.h"

/* Usually it only takes a few milliseconds to get a type */
#define TYPE_TIMEOUT DDS_SECS (2)

struct edge_node {
  char *name;
  struct dds__router_pipeline *pipeline;
  struct dds__router_edge *edge;
};

struct dds_router {
  struct dds__router_config config;
  struct dds_router_registry *registry;
  bool running;
  dds_entity_t *domains; /* same indices as config.domains */
  dds_entity_t *participants;
  uint32_t n_edges;
  struct edge_node *edges;
  struct dds_router_processor **processors; /* same indices as config.processors, NULL if it doesn't exist */
};

const char *dds_router_version (void)
{
  return DDS_ROUTER_VERSION;
}

static dds_return_t create_domain (struct dds_router *r, uint32_t idx)
{
  const struct dds__router_config_domain *domain = &r->config.domains[idx];
  if ((r->domains[idx] = dds_create_domain (domain->id, domain->cyclonedds)) < 0)
  {
    DDS_ERROR ("domain %s: can't be created: %s\n", domain->name, dds_strretcode (r->domains[idx]));
    return r->domains[idx];
  }
  /* A single one for each domain, see dds__router_edge.h */
  dds_qos_t *qos = dds_create_qos ();
  dds_qset_entity_name (qos, "cyclonedds-router");
  r->participants[idx] = dds_create_participant (domain->id, qos, NULL);
  dds_delete_qos (qos);
  if (r->participants[idx] < 0)
  {
    DDS_ERROR ("domain %s: can't create participant: %s\n", domain->name, dds_strretcode (r->participants[idx]));
    return r->participants[idx];
  }
  return DDS_RETCODE_OK;
}

static bool accept_topic (void *arg, const char *topic_name)
{
  return dds__router_config_route_accepts (arg, topic_name);
}

static dds_return_t create_pipeline (struct dds__router_pipeline **pipeline, const struct dds_router *r, const struct dds__router_config_route *route, uint32_t from, uint32_t to)
{
  const struct dds__router_domain_info source = { .name = r->config.domains[from].name, .id = r->config.domains[from].id };
  const struct dds__router_domain_info target = { .name = r->config.domains[to].name, .id = r->config.domains[to].id };
  *pipeline = NULL;
  if (route->components.n == 0)
    return DDS_RETCODE_OK;
  return dds__router_pipeline_new (pipeline, r->registry, route->components.n, route->components.elems, &source, &target);
}

static dds_return_t create_edge (struct dds_router *r, struct dds__router_config_route *route, uint32_t from, uint32_t to)
{
  struct edge_node en;
  dds_return_t rc;
  if ((rc = create_pipeline (&en.pipeline, r, route, from, to)) != DDS_RETCODE_OK)
    return rc;
  (void) ddsrt_asprintf (&en.name, "%s (%s to %s)", route->name, r->config.domains[from].name, r->config.domains[to].name);
  const struct dds__router_edge_config config = {
    .name = en.name,
    .source = r->participants[from],
    .target = r->participants[to],
    .source_domain = { .name = r->config.domains[from].name, .id = r->config.domains[from].id },
    .accept_topic = accept_topic,
    .accept_topic_arg = route,
    .pipeline = en.pipeline,
    .registry = r->registry,
    .type_timeout = TYPE_TIMEOUT,
    .max_samples = route->queue,
    .overflow = route->overflow
  };
  if ((rc = dds__router_edge_new (&en.edge, &config)) != DDS_RETCODE_OK)
  {
    DDS_ERROR ("%s: can't be created: %s\n", en.name, dds_strretcode (rc));
    dds__router_pipeline_free (en.pipeline);
    ddsrt_free (en.name);
    return rc;
  }
  r->edges = ddsrt_realloc (r->edges, (r->n_edges + 1) * sizeof (*r->edges));
  r->edges[r->n_edges++] = en;
  return DDS_RETCODE_OK;
}

static dds_return_t create_processor (struct dds_router_processor **processor, const struct dds_router *r, uint32_t idx, bool validate)
{
  const struct dds__router_processor_config config = {
    .registry = r->registry,
    .config = &r->config,
    .processor = &r->config.processors[idx],
    .participants = validate ? NULL : r->participants,
    .type_timeout = TYPE_TIMEOUT
  };
  return dds__router_processor_new (processor, &config);
}

static dds_return_t create_entities (struct dds_router *r)
{
  dds_return_t rc;
  for (uint32_t i = 0; i < r->config.n_domains; i++)
    if ((rc = create_domain (r, i)) != DDS_RETCODE_OK)
      return rc;
  if (r->config.n_domains > 0 && (rc = dds__router_registry_create_types (r->registry, r->participants[0])) != DDS_RETCODE_OK)
    return rc;
  for (uint32_t i = 0; i < r->config.n_routes; i++)
  {
    struct dds__router_config_route *route = &r->config.routes[i];
    for (uint32_t j = 0; j < route->from.n; j++)
      for (uint32_t k = 0; k < route->to.n; k++)
        if (route->from.idx[j] != route->to.idx[k] && (rc = create_edge (r, route, route->from.idx[j], route->to.idx[k])) != DDS_RETCODE_OK)
          return rc;
  }
  for (uint32_t i = 0; i < r->config.n_processors; i++)
    if ((rc = create_processor (&r->processors[i], r, i, false)) != DDS_RETCODE_OK)
      return rc;
  for (uint32_t i = 0; i < r->config.n_processors; i++)
    if ((rc = dds__router_processor_start (r->processors[i])) != DDS_RETCODE_OK)
      return rc;
  for (uint32_t i = 0; i < r->n_edges; i++)
    if ((rc = dds__router_edge_start (r->edges[i].edge)) != DDS_RETCODE_OK)
      return rc;
  return DDS_RETCODE_OK;
}

static void delete_entities (struct dds_router *r)
{
  for (uint32_t i = 0; i < r->n_edges; i++)
  {
    dds__router_edge_free (r->edges[i].edge);
    dds__router_pipeline_free (r->edges[i].pipeline);
    ddsrt_free (r->edges[i].name);
  }
  ddsrt_free (r->edges);
  r->edges = NULL;
  r->n_edges = 0;
  for (uint32_t i = 0; i < r->config.n_processors; i++)
  {
    dds__router_processor_free (r->processors[i]);
    r->processors[i] = NULL;
  }
  for (uint32_t i = 0; i < r->config.n_domains; i++)
  {
    if (r->domains[i] > 0)
      (void) dds_delete (r->domains[i]);
    r->domains[i] = r->participants[i] = 0;
  }
}

/* Loads the plugins and types and checks the parameters of all components */
static dds_return_t load_plugins (struct dds_router *r)
{
  dds_return_t rc;
  for (uint32_t i = 0; i < r->config.plugins.n; i++)
    if ((rc = dds__router_registry_load (r->registry, r->config.plugins.elems[i])) != DDS_RETCODE_OK)
      return rc;
  if ((rc = dds__router_registry_add_types (r->registry, r->config.types.n, r->config.types.elems)) != DDS_RETCODE_OK)
    return rc;
  for (uint32_t i = 0; i < r->config.n_routes; i++)
  {
    const struct dds__router_config_route *route = &r->config.routes[i];
    struct dds__router_pipeline *pipeline;
    if ((rc = create_pipeline (&pipeline, r, route, route->from.idx[0], route->to.idx[0])) != DDS_RETCODE_OK)
      return rc;
    dds__router_pipeline_free (pipeline);
    for (uint32_t j = 0; route->mesh && j < route->components.n; j++)
    {
      const struct dds_router_params *component = route->components.elems[j];
      if (dds__router_registry_find (r->registry, component->name)->flags & DDS_ROUTER_MODIFIES)
        return dds_router_params_error (component, "not allowed in a mesh because it changes the data, use separate routes");
    }
  }
  for (uint32_t i = 0; i < r->config.n_processors; i++)
  {
    struct dds_router_processor *processor;
    if ((rc = create_processor (&processor, r, i, true)) != DDS_RETCODE_OK)
      return rc;
    dds__router_processor_free (processor);
  }
  return DDS_RETCODE_OK;
}

dds_return_t dds_router_create (dds_router_t **router, uint32_t n_sources, const char * const *sources)
{
  if (router == NULL || n_sources == 0 || sources == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  struct dds_router *r = ddsrt_malloc (sizeof (*r));
  memset (r, 0, sizeof (*r));
  dds_return_t rc = dds__router_config_init (&r->config, n_sources, sources);
  if (rc != DDS_RETCODE_OK)
  {
    ddsrt_free (r);
    return rc;
  }
  r->registry = dds__router_registry_new ();
  r->domains = ddsrt_calloc (r->config.n_domains, sizeof (*r->domains));
  r->participants = ddsrt_calloc (r->config.n_domains, sizeof (*r->participants));
  r->processors = ddsrt_calloc (r->config.n_processors + 1, sizeof (*r->processors));
  if ((rc = load_plugins (r)) != DDS_RETCODE_OK)
  {
    dds_router_delete (r);
    return rc;
  }
  *router = r;
  return DDS_RETCODE_OK;
}

dds_return_t dds_router_start (dds_router_t *router)
{
  if (router == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (router->running)
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  const dds_return_t rc = create_entities (router);
  if (rc != DDS_RETCODE_OK)
    delete_entities (router);
  router->running = (rc == DDS_RETCODE_OK);
  return rc;
}

void dds_router_stop (dds_router_t *router)
{
  if (router == NULL || !router->running)
    return;
  delete_entities (router);
  router->running = false;
}

void dds_router_delete (dds_router_t *router)
{
  if (router == NULL)
    return;
  dds_router_stop (router);
  dds__router_registry_free (router->registry);
  dds__router_config_fini (&router->config);
  ddsrt_free (router->domains);
  ddsrt_free (router->participants);
  ddsrt_free (router->processors);
  ddsrt_free (router);
}
