// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_PARAMS_H
#define DDS__ROUTER_PARAMS_H

#include <stdint.h>

#include "dds/router/plugin.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* An element of the configuration for which the router itself doesn't know the meaning */
struct dds_router_params {
  char *name;
  char *source; /* where it is, for messages */
  int line;
  char *text;
  uint32_t n_attrs;
  struct dds__router_attr { char *name, *value; } *attrs;
  uint32_t n_children;
  struct dds_router_params **children;
};

/** @brief Creates an element without any contents */
struct dds_router_params *dds__router_params_new (const char *name, const char *source, int line);

/** @brief Frees the element and its children, may be NULL */
void dds__router_params_free (struct dds_router_params *params);

/** @brief Adds an attribute, takes ownership of the value */
void dds__router_params_add_attr (struct dds_router_params *params, const char *name, char *value);

/** @brief Sets the text, takes ownership of it */
void dds__router_params_set_text (struct dds_router_params *params, char *text);

/** @brief Adds a child, takes ownership of it */
void dds__router_params_add_child (struct dds_router_params *params, struct dds_router_params *child);

/**
 * @brief Expands environment variables, but not those depending on the route
 *
 * @returns the new string, or NULL if there is an error (which is logged)
 */
char *dds__router_expand_env (const char *str);

struct dds__router_domain_info {
  const char *name;
  dds_domainid_t id;
};

/** @brief Expands the variables depending on the route */
char *dds__router_expand_route (const char *str, const struct dds__router_domain_info *source, const struct dds__router_domain_info *target);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_PARAMS_H */
