// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dds/ddsrt/environ.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"

#include "dds__router_params.h"

struct dds_router_params *dds__router_params_new (const char *name, const char *source, int line)
{
  struct dds_router_params *p = ddsrt_calloc (1, sizeof (*p));
  p->name = ddsrt_strdup (name);
  p->source = ddsrt_strdup (source);
  p->line = line;
  p->text = ddsrt_strdup ("");
  return p;
}

void dds__router_params_free (struct dds_router_params *params)
{
  if (params == NULL)
    return;
  for (uint32_t i = 0; i < params->n_attrs; i++)
  {
    ddsrt_free (params->attrs[i].name);
    ddsrt_free (params->attrs[i].value);
  }
  for (uint32_t i = 0; i < params->n_children; i++)
    dds__router_params_free (params->children[i]);
  ddsrt_free (params->attrs);
  ddsrt_free (params->children);
  ddsrt_free (params->name);
  ddsrt_free (params->source);
  ddsrt_free (params->text);
  ddsrt_free (params);
}

void dds__router_params_add_attr (struct dds_router_params *params, const char *name, char *value)
{
  params->attrs = ddsrt_realloc (params->attrs, (params->n_attrs + 1) * sizeof (*params->attrs));
  params->attrs[params->n_attrs].name = ddsrt_strdup (name);
  params->attrs[params->n_attrs++].value = value;
}

void dds__router_params_set_text (struct dds_router_params *params, char *text)
{
  ddsrt_free (params->text);
  params->text = text;
}

void dds__router_params_add_child (struct dds_router_params *params, struct dds_router_params *child)
{
  params->children = ddsrt_realloc (params->children, (params->n_children + 1) * sizeof (*params->children));
  params->children[params->n_children++] = child;
}

/*** variables ***/

static void append (char **dst, const char *src, size_t n)
{
  const size_t len = *dst ? strlen (*dst) : 0;
  *dst = ddsrt_realloc (*dst, len + n + 1);
  memcpy (*dst + len, src, n);
  (*dst)[len + n] = 0;
}

/* Returns the length of the variable reference at the start of the string, 0 if there is none */
static size_t variable_length (const char *str)
{
  if (str[0] != '$' || str[1] != '{')
    return 0;
  uint32_t nest = 0;
  for (size_t i = 1; str[i]; i++)
  {
    if (str[i] == '{')
      nest++;
    else if (str[i] == '}' && --nest == 0)
      return i + 1;
  }
  return 0;
}

enum route_variable { NOT_A_ROUTE_VARIABLE, SOURCE_NAME, SOURCE_ID, TARGET_NAME, TARGET_ID };

static enum route_variable get_route_variable (const char *str, size_t len)
{
  static const char *names[] = { "", "${source.name}", "${source.id}", "${target.name}", "${target.id}" };
  for (int i = SOURCE_NAME; i <= TARGET_ID; i++)
    if (strlen (names[i]) == len && strncmp (str, names[i], len) == 0)
      return (enum route_variable) i;
  return NOT_A_ROUTE_VARIABLE;
}

char *dds__router_expand_env (const char *str)
{
  char *result = ddsrt_strdup ("");
  while (*str)
  {
    const size_t len = variable_length (str);
    if (len == 0)
      append (&result, str++, 1);
    else
    {
      if (get_route_variable (str, len) != NOT_A_ROUTE_VARIABLE)
        append (&result, str, len);
      else
      {
        char *var = ddsrt_strndup (str, len);
        /* else a misspelled one would silently be replaced by nothing */
        const bool invalid = (strncmp (var, "${source.", 9) == 0 || strncmp (var, "${target.", 9) == 0);
        char *value = invalid ? NULL : ddsrt_expand_envvars (var, 0);
        if (invalid)
          DDS_ERROR ("unknown variable %s\n", var);
        ddsrt_free (var);
        if (value == NULL)
        {
          ddsrt_free (result);
          return NULL;
        }
        append (&result, value, strlen (value));
        ddsrt_free (value);
      }
      str += len;
    }
  }
  return result;
}

char *dds__router_expand_route (const char *str, const struct dds__router_domain_info *source, const struct dds__router_domain_info *target)
{
  char *result = ddsrt_strdup ("");
  while (*str)
  {
    const size_t len = variable_length (str);
    const enum route_variable var = get_route_variable (str, len);
    if (var == NOT_A_ROUTE_VARIABLE)
    {
      append (&result, str++, 1);
      continue;
    }
    const struct dds__router_domain_info *domain = (var == SOURCE_NAME || var == SOURCE_ID) ? source : target;
    char id[16];
    (void) snprintf (id, sizeof (id), "%"PRIu32, domain->id);
    const char *value = (var == SOURCE_NAME || var == TARGET_NAME) ? domain->name : id;
    append (&result, value, strlen (value));
    str += len;
  }
  return result;
}

/*** public interface ***/

const char *dds_router_params_name (const dds_router_params_t *params)
{
  return params->name;
}

const char *dds_router_params_attr (const dds_router_params_t *params, const char *name)
{
  for (uint32_t i = 0; i < params->n_attrs; i++)
    if (strcmp (params->attrs[i].name, name) == 0)
      return params->attrs[i].value;
  return NULL;
}

const char *dds_router_params_text (const dds_router_params_t *params)
{
  return params->text;
}

const dds_router_params_t *dds_router_params_child (const dds_router_params_t *params, uint32_t index)
{
  return (index < params->n_children) ? params->children[index] : NULL;
}

static bool in_list (const char *list, const char *name)
{
  const size_t len = strlen (name);
  while (*list)
  {
    const size_t n = strcspn (list, " ");
    if (n == len && strncmp (list, name, n) == 0)
      return true;
    list += n;
    list += strspn (list, " ");
  }
  return false;
}

dds_return_t dds_router_params_check (const dds_router_params_t *params, const char *attrs, const char *children)
{
  for (uint32_t i = 0; i < params->n_attrs; i++)
  {
    if (!in_list (attrs, params->attrs[i].name))
    {
      DDS_ERROR ("%s:%d: unknown attribute \"%s\" of \"%s\"\n", params->source, params->line, params->attrs[i].name, params->name);
      return DDS_RETCODE_BAD_PARAMETER;
    }
  }
  for (uint32_t i = 0; i < params->n_children; i++)
  {
    const struct dds_router_params *child = params->children[i];
    if (!in_list (children, child->name))
    {
      DDS_ERROR ("%s:%d: unknown element \"%s\" in \"%s\"\n", child->source, child->line, child->name, params->name);
      return DDS_RETCODE_BAD_PARAMETER;
    }
  }
  return DDS_RETCODE_OK;
}

dds_return_t dds_router_params_duration (const dds_router_params_t *params, const char *name, dds_duration_t *value)
{
  /* same units as in the configuration of Cyclone */
  static const struct { const char *name; double factor; } units[] = {
    { "ns", 1 }, { "us", 1e3 }, { "ms", 1e6 }, { "s", 1e9 }, { "min", 60e9 }, { "hr", 3600e9 }, { "day", 86400e9 }
  };
  const char *str = dds_router_params_attr (params, name);
  if (str == NULL)
    return DDS_RETCODE_OK;
  if (strcmp (str, "inf") == 0)
  {
    *value = DDS_INFINITY;
    return DDS_RETCODE_OK;
  }
  if (*str >= '0' && *str <= '9')
  {
    char *end;
    const double x = strtod (str, &end);
    end += strspn (end, " ");
    for (size_t i = 0; i < sizeof (units) / sizeof (units[0]); i++)
    {
      if (strcmp (units[i].name, end) == 0 && x * units[i].factor < 9e18)
      {
        *value = (dds_duration_t) (x * units[i].factor);
        return DDS_RETCODE_OK;
      }
    }
  }
  return dds_router_params_error (params, "invalid duration, use a number and a unit, e.g. \"100ms\", or \"inf\"");
}

dds_return_t dds_router_params_error (const dds_router_params_t *params, const char *message)
{
  DDS_ERROR ("%s:%d: %s: %s\n", params->source, params->line, params->name, message);
  return DDS_RETCODE_BAD_PARAMETER;
}
