// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include "std_transforms.h"

/* <TopicRename match="rt_*" replace="${source.name}_\1" prefix="..." postfix="..."/>, applies only
   to topics that match, or to all if there is no such attribute. */

struct topic_rename {
  const char *match;
  const char *replace;
  const char *prefix;
  const char *postfix;
};

static const char *get_attr (const dds_router_params_t *params, const char *name, const char *default_value)
{
  const char *value = dds_router_params_attr (params, name);
  return value ? value : default_value;
}

static dds_return_t topic_rename_create (const dds_router_params_t *params, void **state)
{
  dds_return_t rc;
  if ((rc = dds_router_params_check (params, "match replace prefix postfix", "")) != DDS_RETCODE_OK)
    return rc;
  const struct topic_rename t = {
    .match = get_attr (params, "match", "*"),
    .replace = dds_router_params_attr (params, "replace"),
    .prefix = get_attr (params, "prefix", ""),
    .postfix = get_attr (params, "postfix", "")
  };
  if (t.replace == NULL && *t.prefix == 0 && *t.postfix == 0)
    return dds_router_params_error (params, "requires at least one of the attributes \"replace\", \"prefix\" and \"postfix\"");
  if (t.replace && (rc = check_replacement (params, t.match, t.replace)) != DDS_RETCODE_OK)
    return rc;
  struct topic_rename *copy = dds_alloc (sizeof (*copy));
  *copy = t;
  *state = copy;
  return DDS_RETCODE_OK;
}

static void topic_rename_destroy (void *state)
{
  dds_free (state);
}

static dds_router_verdict_t topic_rename_on_endpoint (void *state, dds_router_endpoint_t *endpoint)
{
  const struct topic_rename *t = state;
  char *replacement = t->replace ? dds_router_endpoint_expand (endpoint, t->replace) : NULL;
  const char *topic = dds_router_endpoint_topic (endpoint);
  char *replaced = replace_pattern (t->match, replacement ? replacement : topic, topic);
  dds_free (replacement);
  if (replaced == NULL)
    return DDS_ROUTER_PASS;
  char *prefix = dds_router_endpoint_expand (endpoint, t->prefix);
  char *postfix = dds_router_endpoint_expand (endpoint, t->postfix);
  char *name = concat (prefix, replaced, postfix);
  /* fails if the name is empty, forwarding it with the original name isn't what was asked for */
  const dds_return_t rc = dds_router_endpoint_set_topic (endpoint, name);
  dds_free (name);
  dds_free (postfix);
  dds_free (prefix);
  dds_free (replaced);
  return (rc == DDS_RETCODE_OK) ? DDS_ROUTER_PASS : DDS_ROUTER_DROP;
}

const dds_router_transform_ops_t topic_rename_ops = {
  .flags = DDS_ROUTER_MODIFIES,
  .create = topic_rename_create,
  .destroy = topic_rename_destroy,
  .on_endpoint = topic_rename_on_endpoint
};
