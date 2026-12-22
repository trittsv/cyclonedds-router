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
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dds/ddsrt/environ.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"
#include "dds/ddsrt/strtol.h"
#include "dds/ddsrt/xmlparser.h"

#include "dds__router_config.h"

#define DEFAULT_QUEUE 1000u

/* What can only be checked once everything has been read */
struct route_refs {
  char *from;
  char *to;
  const char *source;
  int line;
};

/* Text of an embedded element */
struct capture {
  char *text;
  size_t len, size;
  char **names; /* of the elements that are still open */
  uint32_t depth;
  bool in_tag; /* the '>' is still missing */
};

struct parser {
  struct dds__router_config *config;
  struct route_refs *refs; /* same indices as config->routes */
  const char *source;
  struct capture capture;
  struct dds_router_params **params; /* stack of open elements that are up to plugins */
  uint32_t params_depth;
  bool error; /* the parser reported an error */
  /* attributes of the current element, needed for reporting missing ones */
  bool has_id;
  bool has_topic;
};

enum element {
  ELEM_NONE, /* the parser uses 0 for the parent of the root */
  ELEM_ROOT,
  ELEM_DOMAINS,
  ELEM_DOMAIN,
  ELEM_CYCLONEDDS, /* and everything in it */
  ELEM_ROUTES,
  ELEM_ROUTE,
  ELEM_MESH,
  ELEM_INCLUDE,
  ELEM_EXCLUDE,
  ELEM_PLUGINS,
  ELEM_TYPES,
  ELEM_PROCESSORS,
  ELEM_PARAMS /* a plugin or a component, and everything in it */
};

static const struct { enum element elem, parent; const char *name; } elements[] = {
  { ELEM_ROOT, ELEM_NONE, "CycloneDDSRouter" },
  { ELEM_DOMAINS, ELEM_ROOT, "Domains" },
  { ELEM_DOMAIN, ELEM_DOMAINS, "Domain" },
  { ELEM_CYCLONEDDS, ELEM_DOMAIN, "CycloneDDS" },
  { ELEM_PLUGINS, ELEM_ROOT, "Plugins" },
  { ELEM_PARAMS, ELEM_PLUGINS, "Plugin" },
  { ELEM_TYPES, ELEM_ROOT, "Types" },
  { ELEM_PARAMS, ELEM_TYPES, "Idl" },
  { ELEM_PARAMS, ELEM_TYPES, "TypeMap" },
  { ELEM_PROCESSORS, ELEM_ROOT, "Processors" },
  { ELEM_ROUTES, ELEM_ROOT, "Routes" },
  { ELEM_ROUTE, ELEM_ROUTES, "Route" },
  { ELEM_MESH, ELEM_ROUTES, "Mesh" },
  { ELEM_INCLUDE, ELEM_ROUTE, "Include" },
  { ELEM_EXCLUDE, ELEM_ROUTE, "Exclude" },
  { ELEM_INCLUDE, ELEM_MESH, "Include" },
  { ELEM_EXCLUDE, ELEM_MESH, "Exclude" }
};

static int error (const char *source, int line, const char *fmt, ...)
{
  char msg[512];
  va_list ap;
  va_start (ap, fmt);
  (void) vsnprintf (msg, sizeof (msg), fmt, ap);
  va_end (ap);
  DDS_ERROR ("%s:%d: %s\n", source, line, msg);
  return -1;
}

static const char *element_name (enum element elem)
{
  for (size_t i = 0; i < sizeof (elements) / sizeof (elements[0]); i++)
    if (elements[i].elem == elem)
      return elements[i].name;
  return "";
}

/*** embedded elements ***/

static void capture_append (struct capture *c, const char *str)
{
  const size_t n = strlen (str);
  if (c->len + n + 1 > c->size)
  {
    c->size = 2 * (c->len + n + 1);
    c->text = ddsrt_realloc (c->text, c->size);
  }
  memcpy (c->text + c->len, str, n + 1);
  c->len += n;
}

static void capture_append_escaped (struct capture *c, const char *str)
{
  for (; *str; str++)
  {
    const char plain[2] = { *str, 0 };
    switch (*str)
    {
      case '&': capture_append (c, "&amp;"); break;
      case '<': capture_append (c, "&lt;"); break;
      case '>': capture_append (c, "&gt;"); break;
      case '"': capture_append (c, "&quot;"); break;
      default: capture_append (c, plain); break;
    }
  }
}

static void capture_end_tag (struct capture *c)
{
  if (c->in_tag)
    capture_append (c, ">");
  c->in_tag = false;
}

static void capture_open (struct capture *c, const char *name)
{
  capture_end_tag (c);
  capture_append (c, "<");
  capture_append (c, name);
  c->in_tag = true;
  c->names = ddsrt_realloc (c->names, (c->depth + 1) * sizeof (*c->names));
  c->names[c->depth++] = ddsrt_strdup (name);
}

static void capture_attr (struct capture *c, const char *name, const char *value)
{
  capture_append (c, " ");
  capture_append (c, name);
  capture_append (c, "=\"");
  capture_append_escaped (c, value);
  capture_append (c, "\"");
}

static void capture_close (struct capture *c)
{
  char *name = c->names[--c->depth];
  capture_end_tag (c);
  capture_append (c, "</");
  capture_append (c, name);
  capture_append (c, ">");
  ddsrt_free (name);
}

static void capture_fini (struct capture *c)
{
  while (c->depth > 0)
    ddsrt_free (c->names[--c->depth]);
  ddsrt_free (c->names);
  ddsrt_free (c->text);
  memset (c, 0, sizeof (*c));
}

/*** elements for plugins ***/

static void add_component (struct dds__router_components *components, struct dds_router_params *elem)
{
  components->elems = ddsrt_realloc (components->elems, (components->n + 1) * sizeof (*components->elems));
  components->elems[components->n++] = elem;
}

/* "components" is where to add it if it is the outermost one */
static void open_params (struct parser *p, struct dds__router_components *components, const char *name, int line)
{
  struct dds_router_params *elem = dds__router_params_new (name, p->source, line);
  if (p->params_depth == 0)
    add_component (components, elem);
  else
    dds__router_params_add_child (p->params[p->params_depth - 1], elem);
  p->params = ddsrt_realloc (p->params, (p->params_depth + 1) * sizeof (*p->params));
  p->params[p->params_depth++] = elem;
}

/*** parser callbacks ***/

static struct dds__router_config_domain *current_domain (const struct parser *p)
{
  return &p->config->domains[p->config->n_domains - 1];
}

static struct dds__router_config_route *current_route (const struct parser *p)
{
  return &p->config->routes[p->config->n_routes - 1];
}

static struct route_refs *current_refs (const struct parser *p)
{
  return &p->refs[p->config->n_routes - 1];
}

static void set_string (char **dst, char *value)
{
  ddsrt_free (*dst);
  *dst = value;
}

static void add_string (struct dds__router_strings *strings, char *value)
{
  strings->strs = ddsrt_realloc (strings->strs, (strings->n + 1) * sizeof (*strings->strs));
  strings->strs[strings->n++] = value;
}

static void add_domain (struct parser *p)
{
  struct dds__router_config *config = p->config;
  config->domains = ddsrt_realloc (config->domains, (config->n_domains + 1) * sizeof (*config->domains));
  memset (&config->domains[config->n_domains++], 0, sizeof (*config->domains));
}

static void add_route (struct parser *p, bool mesh, int line)
{
  struct dds__router_config *config = p->config;
  config->routes = ddsrt_realloc (config->routes, (config->n_routes + 1) * sizeof (*config->routes));
  p->refs = ddsrt_realloc (p->refs, (config->n_routes + 1) * sizeof (*p->refs));
  config->n_routes++;
  struct dds__router_config_route *route = current_route (p);
  memset (route, 0, sizeof (*route));
  route->mesh = mesh;
  route->queue = DEFAULT_QUEUE;
  route->overflow = DDS__ROUTER_OVERFLOW_DROP_OLDEST;
  *current_refs (p) = (struct route_refs) { .from = NULL, .to = NULL, .source = p->source, .line = line };
}

static int proc_elem_open (void *varg, uintptr_t parentinfo, uintptr_t *eleminfo, const char *name, int line)
{
  struct parser *p = varg;
  const enum element parent = (enum element) parentinfo;
  enum element elem = ELEM_NONE;
  if (parent == ELEM_CYCLONEDDS)
    elem = ELEM_CYCLONEDDS;
  for (size_t i = 0; elem == ELEM_NONE && i < sizeof (elements) / sizeof (elements[0]); i++)
    if (elements[i].parent == parent && strcmp (elements[i].name, name) == 0)
      elem = elements[i].elem;
  /* anything unknown in these has to be a component */
  if (elem == ELEM_NONE && (parent == ELEM_PROCESSORS || parent == ELEM_ROUTE || parent == ELEM_MESH || parent == ELEM_PARAMS))
    elem = ELEM_PARAMS;
  *eleminfo = (uintptr_t) elem;
  switch (elem)
  {
    case ELEM_NONE:
      if (parent == ELEM_NONE)
        return error (p->source, line, "root element is \"%s\" instead of \"%s\"", name, element_name (ELEM_ROOT));
      return error (p->source, line, "unknown element \"%s\" in \"%s\"", name, element_name (parent));
    case ELEM_DOMAIN:
      add_domain (p);
      p->has_id = false;
      break;
    case ELEM_CYCLONEDDS:
      if (parent == ELEM_DOMAIN && p->capture.text)
        return error (p->source, line, "more than one \"%s\"", name);
      capture_open (&p->capture, name);
      break;
    case ELEM_ROUTE:
    case ELEM_MESH:
      add_route (p, elem == ELEM_MESH, line);
      break;
    case ELEM_INCLUDE:
    case ELEM_EXCLUDE:
      p->has_topic = false;
      break;
    case ELEM_PARAMS:
      open_params (p, (parent == ELEM_PLUGINS) ? &p->config->plugins : (parent == ELEM_TYPES) ? &p->config->types : (parent == ELEM_PROCESSORS) ? &p->config->processor_elems : (parent == ELEM_PARAMS) ? NULL : &current_route (p)->components, name, line);
      break;
    case ELEM_ROOT:
    case ELEM_PLUGINS:
    case ELEM_TYPES:
    case ELEM_PROCESSORS:
    case ELEM_DOMAINS:
    case ELEM_ROUTES:
      break;
  }
  return 0;
}

static bool parse_uint32 (const char *value, int64_t min, int64_t max, uint32_t *x)
{
  char *end;
  int64_t tmp;
  if (*value < '0' || *value > '9' || ddsrt_strtoint64 (value, &end, 10, &tmp) != DDS_RETCODE_OK || *end != 0 || tmp < min || tmp > max)
    return false;
  *x = (uint32_t) tmp;
  return true;
}

static bool parse_overflow (const char *value, enum dds__router_overflow *overflow)
{
  *overflow = (strcmp (value, "drop-newest") == 0) ? DDS__ROUTER_OVERFLOW_DROP_NEWEST : DDS__ROUTER_OVERFLOW_DROP_OLDEST;
  return *overflow == DDS__ROUTER_OVERFLOW_DROP_NEWEST || strcmp (value, "drop-oldest") == 0;
}

static int proc_attr (void *varg, uintptr_t eleminfo, const char *name, const char *raw_value, int line)
{
  struct parser *p = varg;
  const enum element elem = (enum element) eleminfo;
  if (elem == ELEM_CYCLONEDDS)
  {
    /* expanding variables is up to Cyclone */
    capture_attr (&p->capture, name, raw_value);
    return 0;
  }
  if (elem == ELEM_ROOT && (strncmp (name, "xmlns", 5) == 0 || strcmp (name, "xsi:schemaLocation") == 0))
    return 0;

  if (elem == ELEM_PARAMS)
  {
    char *expanded = dds__router_expand_env (raw_value);
    if (expanded == NULL)
      return error (p->source, line, "can't expand \"%s\"", raw_value);
    dds__router_params_add_attr (p->params[p->params_depth - 1], name, expanded);
    return 0;
  }

  /* same syntax as in the configuration of Cyclone */
  char *value = ddsrt_expand_envvars (raw_value, 0);
  if (value == NULL)
    return error (p->source, line, "can't expand \"%s\"", raw_value);

  bool known = true, valid = true;
  char **string = NULL; /* takes ownership of the value */
  if (elem == ELEM_DOMAIN && strcmp (name, "name") == 0)
    string = &current_domain (p)->name;
  else if (elem == ELEM_DOMAIN && strcmp (name, "id") == 0)
    p->has_id = valid = parse_uint32 (value, 0, (int64_t) DDS_DOMAIN_DEFAULT - 1, &current_domain (p)->id);
  else if (elem == ELEM_DOMAIN && strcmp (name, "config") == 0)
    string = &current_domain (p)->cyclonedds;
  else if ((elem == ELEM_ROUTE || elem == ELEM_MESH) && strcmp (name, "name") == 0)
    string = &current_route (p)->name;
  else if ((elem == ELEM_ROUTE && strcmp (name, "from") == 0) || (elem == ELEM_MESH && strcmp (name, "domains") == 0))
    string = &current_refs (p)->from;
  else if (elem == ELEM_ROUTE && strcmp (name, "to") == 0)
    string = &current_refs (p)->to;
  else if ((elem == ELEM_ROUTE || elem == ELEM_MESH) && strcmp (name, "queue") == 0)
    valid = parse_uint32 (value, 1, INT32_MAX, &current_route (p)->queue);
  else if ((elem == ELEM_ROUTE || elem == ELEM_MESH) && strcmp (name, "overflow") == 0)
    valid = parse_overflow (value, &current_route (p)->overflow);
  else if ((elem == ELEM_INCLUDE || elem == ELEM_EXCLUDE) && strcmp (name, "topic") == 0 && !p->has_topic)
  {
    struct dds__router_config_route *route = current_route (p);
    p->has_topic = valid = (*value != 0);
    if (valid)
    {
      add_string ((elem == ELEM_INCLUDE) ? &route->include : &route->exclude, value);
      return 0;
    }
  }
  else
    known = false;

  if (string && *value != 0)
  {
    set_string (string, value);
    return 0;
  }
  int ret = 0;
  if (!known)
    ret = error (p->source, line, "unknown attribute \"%s\" of \"%s\"", name, element_name (elem));
  else if (string || !valid)
    ret = error (p->source, line, "invalid value \"%s\" for attribute \"%s\" of \"%s\"", value, name, element_name (elem));
  ddsrt_free (value);
  return ret;
}

static int proc_elem_data (void *varg, uintptr_t eleminfo, const char *data, int line)
{
  struct parser *p = varg;
  const enum element elem = (enum element) eleminfo;
  if (elem == ELEM_PARAMS)
  {
    char *expanded = dds__router_expand_env (data);
    if (expanded == NULL)
      return error (p->source, line, "can't expand \"%s\"", data);
    dds__router_params_set_text (p->params[p->params_depth - 1], expanded);
    return 0;
  }
  if (elem != ELEM_CYCLONEDDS)
    return error (p->source, line, "unexpected text in \"%s\"", element_name (elem));
  capture_end_tag (&p->capture);
  capture_append_escaped (&p->capture, data);
  return 0;
}

static int close_domain (struct parser *p, int line)
{
  struct dds__router_config *config = p->config;
  struct dds__router_config_domain *domain = current_domain (p);
  if (domain->name == NULL || !p->has_id)
    return error (p->source, line, "\"Domain\" requires attributes \"name\" and \"id\"");
  if (strpbrk (domain->name, ", \t\r\n"))
    return error (p->source, line, "domain name \"%s\" contains a comma or white space", domain->name);
  for (uint32_t i = 0; i + 1 < config->n_domains; i++)
  {
    if (strcmp (config->domains[i].name, domain->name) == 0)
      return error (p->source, line, "there already is a domain with name \"%s\"", domain->name);
    /* Cyclone allows each only once in a process */
    if (config->domains[i].id == domain->id)
      return error (p->source, line, "domains \"%s\" and \"%s\" have the same id", config->domains[i].name, domain->name);
  }
  if (domain->cyclonedds && p->capture.text)
  {
    /* Cyclone takes a list in which later ones override earlier ones */
    char *both;
    (void) ddsrt_asprintf (&both, "%s,%s", domain->cyclonedds, p->capture.text);
    set_string (&domain->cyclonedds, both);
  }
  else if (domain->cyclonedds == NULL)
    domain->cyclonedds = ddsrt_strdup (p->capture.text ? p->capture.text : "");
  capture_fini (&p->capture);
  return 0;
}

static int close_route (struct parser *p, int line)
{
  struct dds__router_config *config = p->config;
  struct dds__router_config_route *route = current_route (p);
  const struct route_refs *refs = current_refs (p);
  if (route->name == NULL || refs->from == NULL || (!route->mesh && refs->to == NULL))
    return route->mesh ? error (p->source, line, "\"Mesh\" requires attributes \"name\" and \"domains\"")
                       : error (p->source, line, "\"Route\" requires attributes \"name\", \"from\" and \"to\"");
  for (uint32_t i = 0; i + 1 < config->n_routes; i++)
    if (strcmp (config->routes[i].name, route->name) == 0)
      return error (p->source, line, "there already is a route with name \"%s\"", route->name);
  return 0;
}

static int proc_elem_close (void *varg, uintptr_t eleminfo, int line)
{
  struct parser *p = varg;
  const enum element elem = (enum element) eleminfo;
  switch (elem)
  {
    case ELEM_DOMAIN:
      return close_domain (p, line);
    case ELEM_CYCLONEDDS:
      capture_close (&p->capture);
      return 0;
    case ELEM_PARAMS:
      p->params_depth--;
      return 0;
    case ELEM_ROUTE:
    case ELEM_MESH:
      return close_route (p, line);
    case ELEM_INCLUDE:
    case ELEM_EXCLUDE:
      return p->has_topic ? 0 : error (p->source, line, "\"%s\" requires attribute \"topic\"", element_name (elem));
    default:
      return 0;
  }
}

static void proc_error (void *varg, const char *msg, int line)
{
  /* also called if one of the callbacks fails, that is already reported */
  struct parser *p = varg;
  p->error = true;
  if (strncmp (msg, "failed in", 9) != 0 && strncmp (msg, "parse children", 14) != 0)
    (void) error (p->source, line, "%s", msg);
}

/*** interface ***/

static uint32_t count_elements (const struct dds__router_config *config)
{
  return config->n_domains + config->n_routes + config->plugins.n + config->types.n + config->processor_elems.n;
}

static bool parse_source (struct parser *p, const char *source)
{
  static const struct ddsrt_xmlp_callbacks cb = {
    .elem_open = proc_elem_open,
    .attr = proc_attr,
    .elem_data = proc_elem_data,
    .elem_close = proc_elem_close,
    .error = proc_error
  };
  struct ddsrt_xmlp_state *st;
  FILE *fp = NULL;
  const uint32_t n_before = count_elements (p->config);
  if (source[0] == '<')
  {
    p->source = "command line";
    st = ddsrt_xmlp_new_string (source, p, &cb);
  }
  else
  {
    p->source = (strncmp (source, "file://", 7) == 0) ? source + 7 : source;
    DDSRT_WARNING_MSVC_OFF (4996);
    fp = fopen (p->source, "r");
    DDSRT_WARNING_MSVC_ON (4996);
    if (fp == NULL)
    {
      DDS_ERROR ("%s: can't open configuration file\n", p->source);
      return false;
    }
    st = ddsrt_xmlp_new_file (fp, p, &cb);
  }
  bool ok = (ddsrt_xmlp_parse (st) >= 0);
  ddsrt_xmlp_free (st);
  if (fp)
    (void) fclose (fp);
  capture_fini (&p->capture);
  if (!ok && !p->error)
    DDS_ERROR ("%s: unexpected content after the root element\n", p->source);
  if (ok && count_elements (p->config) == n_before)
  {
    /* including an empty file, which the parser accepts */
    DDS_ERROR ("%s: contains no domains, routes, processors, types or plugins\n", p->source);
    ok = false;
  }
  return ok;
}

/* The list is in the element "what" with this name */
static bool resolve_domains (struct dds__router_indices *indices, const struct dds__router_config *config, const char *list, const char *source, int line, const char *what, const char *what_name)
{
  char *copy = ddsrt_strdup (list), *cursor = copy, *name;
  bool ok = true;
  while (ok && (name = ddsrt_strsep (&cursor, ",")) != NULL)
  {
    name += strspn (name, " \t\r\n");
    size_t len = strlen (name);
    while (len > 0 && strchr (" \t\r\n", name[len - 1]) != NULL)
      len--;
    name[len] = 0;
    uint32_t i = 0;
    while (i < config->n_domains && strcmp (config->domains[i].name, name) != 0)
      i++;
    if (i == config->n_domains)
      ok = (error (source, line, "%s \"%s\": unknown domain \"%s\"", what, what_name, name) == 0);
    for (uint32_t j = 0; ok && j < indices->n; j++)
      if (indices->idx[j] == i)
        ok = (error (source, line, "%s \"%s\": domain \"%s\" is listed twice", what, what_name, name) == 0);
    if (ok)
    {
      indices->idx = ddsrt_realloc (indices->idx, (indices->n + 1) * sizeof (*indices->idx));
      indices->idx[indices->n++] = i;
    }
  }
  ddsrt_free (copy);
  return ok;
}

static bool resolve_route (const struct dds__router_config *config, struct dds__router_config_route *route, const struct route_refs *refs)
{
  if (!resolve_domains (&route->from, config, refs->from, refs->source, refs->line, "route", route->name) ||
      !resolve_domains (&route->to, config, route->mesh ? refs->from : refs->to, refs->source, refs->line, "route", route->name))
    return false;
  if (route->mesh)
    return route->from.n >= 2 || error (refs->source, refs->line, "mesh \"%s\" has only one domain", route->name) == 0;
  /* use a mesh for that */
  for (uint32_t i = 0; i < route->from.n; i++)
    for (uint32_t j = 0; j < route->to.n; j++)
      if (route->from.idx[i] == route->to.idx[j])
        return error (refs->source, refs->line, "route \"%s\": domain \"%s\" is both source and target", route->name, config->domains[route->from.idx[i]].name) == 0;
  return true;
}

static bool resolve_input (struct dds__router_config *config, struct dds__router_config_processor *processor, const struct dds_router_params *elem)
{
  if (dds_router_params_check (elem, "name domains topic queue overflow", "") != DDS_RETCODE_OK)
    return false;
  const char *name = dds_router_params_attr (elem, "name"), *domains = dds_router_params_attr (elem, "domains");
  const char *topic = dds_router_params_attr (elem, "topic");
  const char *queue = dds_router_params_attr (elem, "queue"), *overflow = dds_router_params_attr (elem, "overflow");
  if (domains == NULL || topic == NULL || *topic == 0)
    return dds_router_params_error (elem, "requires attributes \"domains\" and \"topic\"") == DDS_RETCODE_OK;
  processor->inputs = ddsrt_realloc (processor->inputs, (processor->n_inputs + 1) * sizeof (*processor->inputs));
  struct dds__router_config_input *input = &processor->inputs[processor->n_inputs++];
  *input = (struct dds__router_config_input) {
    .name = name ? name : "", .topic = topic, .queue = DEFAULT_QUEUE, .overflow = DDS__ROUTER_OVERFLOW_DROP_OLDEST
  };
  if ((queue && !parse_uint32 (queue, 1, INT32_MAX, &input->queue)) || (overflow && !parse_overflow (overflow, &input->overflow)))
    return dds_router_params_error (elem, "invalid value for attribute \"queue\" or \"overflow\"") == DDS_RETCODE_OK;
  return resolve_domains (&input->domains, config, domains, elem->source, elem->line, "processor", processor->name);
}

static bool resolve_output (struct dds__router_config *config, struct dds__router_config_processor *processor, const struct dds_router_params *elem)
{
  /* any elements in it are transforms */
  for (uint32_t i = 0; i < elem->n_attrs; i++)
    if (strcmp (elem->attrs[i].name, "name") != 0 && strcmp (elem->attrs[i].name, "domain") != 0 && strcmp (elem->attrs[i].name, "topic") != 0)
      return error (elem->source, elem->line, "unknown attribute \"%s\" of \"Output\"", elem->attrs[i].name) == 0;
  const char *name = dds_router_params_attr (elem, "name"), *domain = dds_router_params_attr (elem, "domain");
  const char *topic = dds_router_params_attr (elem, "topic");
  if (domain == NULL || (topic != NULL && *topic == 0))
    return dds_router_params_error (elem, "requires an attribute \"domain\", and \"topic\" must not be empty") == DDS_RETCODE_OK;
  for (uint32_t i = 0; i < processor->n_outputs; i++)
    if (name && strcmp (processor->outputs[i].name, name) == 0)
      return dds_router_params_error (elem, "there already is an output with this name") == DDS_RETCODE_OK;
  uint32_t idx = 0;
  while (idx < config->n_domains && strcmp (config->domains[idx].name, domain) != 0)
    idx++;
  if (idx == config->n_domains)
    return error (elem->source, elem->line, "processor \"%s\": unknown domain \"%s\"", processor->name, domain) == 0;
  processor->outputs = ddsrt_realloc (processor->outputs, (processor->n_outputs + 1) * sizeof (*processor->outputs));
  processor->outputs[processor->n_outputs++] = (struct dds__router_config_output) {
    .name = name ? name : "", .topic = topic, .domain = idx, .elem = elem
  };
  return true;
}

static bool resolve_processor (struct dds__router_config *config, struct dds__router_config_processor *processor, const struct dds_router_params *elem)
{
  processor->elem = elem;
  if ((processor->name = dds_router_params_attr (elem, "name")) == NULL || *processor->name == 0)
    return dds_router_params_error (elem, "requires an attribute \"name\"") == DDS_RETCODE_OK;
  for (const struct dds__router_config_processor *other = config->processors; other != processor; other++)
    if (strcmp (other->name, processor->name) == 0)
      return error (elem->source, elem->line, "there already is a processor with name \"%s\"", processor->name) == 0;
  for (uint32_t i = 0; i < elem->n_children; i++)
  {
    const struct dds_router_params *child = elem->children[i];
    if (strcmp (child->name, "Input") == 0 && !resolve_input (config, processor, child))
      return false;
    if (strcmp (child->name, "Output") == 0 && !resolve_output (config, processor, child))
      return false;
  }
  return true;
}

static bool resolve_processors (struct dds__router_config *config)
{
  config->n_processors = config->processor_elems.n;
  config->processors = ddsrt_calloc (config->n_processors + 1, sizeof (*config->processors));
  for (uint32_t i = 0; i < config->n_processors; i++)
    if (!resolve_processor (config, &config->processors[i], config->processor_elems.elems[i]))
      return false;
  return true;
}

dds_return_t dds__router_config_init (struct dds__router_config *config, uint32_t n_sources, const char * const *sources)
{
  struct parser p;
  memset (&p, 0, sizeof (p));
  memset (config, 0, sizeof (*config));
  p.config = config;
  bool ok = true;
  for (uint32_t i = 0; ok && i < n_sources; i++)
    ok = parse_source (&p, sources[i]);
  for (uint32_t i = 0; ok && i < config->n_routes; i++)
    ok = resolve_route (config, &config->routes[i], &p.refs[i]);
  ok = ok && resolve_processors (config);
  if (ok && config->n_routes == 0 && config->n_processors == 0)
  {
    DDS_ERROR ("configuration has no routes or processors\n");
    ok = false;
  }
  for (uint32_t i = 0; i < config->n_routes; i++)
  {
    ddsrt_free (p.refs[i].from);
    ddsrt_free (p.refs[i].to);
  }
  ddsrt_free (p.refs);
  ddsrt_free (p.params);
  if (ok)
    return DDS_RETCODE_OK;
  dds__router_config_fini (config);
  return DDS_RETCODE_BAD_PARAMETER;
}

static void free_strings (struct dds__router_strings *strings)
{
  for (uint32_t i = 0; i < strings->n; i++)
    ddsrt_free (strings->strs[i]);
  ddsrt_free (strings->strs);
}

static void free_components (struct dds__router_components *components)
{
  for (uint32_t i = 0; i < components->n; i++)
    dds__router_params_free (components->elems[i]);
  ddsrt_free (components->elems);
}

void dds__router_config_fini (struct dds__router_config *config)
{
  for (uint32_t i = 0; i < config->n_domains; i++)
  {
    ddsrt_free (config->domains[i].name);
    ddsrt_free (config->domains[i].cyclonedds);
  }
  ddsrt_free (config->domains);
  for (uint32_t i = 0; i < config->n_routes; i++)
  {
    struct dds__router_config_route *route = &config->routes[i];
    ddsrt_free (route->name);
    ddsrt_free (route->from.idx);
    ddsrt_free (route->to.idx);
    free_strings (&route->include);
    free_strings (&route->exclude);
    free_components (&route->components);
  }
  ddsrt_free (config->routes);
  for (uint32_t i = 0; i < config->n_processors; i++)
  {
    for (uint32_t j = 0; j < config->processors[i].n_inputs; j++)
      ddsrt_free (config->processors[i].inputs[j].domains.idx);
    ddsrt_free (config->processors[i].inputs);
    ddsrt_free (config->processors[i].outputs);
  }
  ddsrt_free (config->processors);
  free_components (&config->processor_elems);
  free_components (&config->types);
  free_components (&config->plugins);
  memset (config, 0, sizeof (*config));
}

bool dds__router_match_pattern (const char *pattern, const char *str)
{
  const char *star = NULL, *retry = NULL;
  while (*str)
  {
    if (*pattern == '*')
    {
      star = pattern++;
      retry = str;
    }
    else if (*pattern == '?' || *pattern == *str)
    {
      pattern++;
      str++;
    }
    else if (star)
    {
      /* have the last '*' match one more character */
      pattern = star + 1;
      str = ++retry;
    }
    else
      return false;
  }
  while (*pattern == '*')
    pattern++;
  return *pattern == 0;
}

static bool match_any (const struct dds__router_strings *patterns, const char *str)
{
  for (uint32_t i = 0; i < patterns->n; i++)
    if (dds__router_match_pattern (patterns->strs[i], str))
      return true;
  return false;
}

bool dds__router_config_route_accepts (const struct dds__router_config_route *route, const char *topic_name)
{
  return (route->include.n == 0 || match_any (&route->include, topic_name)) && !match_any (&route->exclude, topic_name);
}
