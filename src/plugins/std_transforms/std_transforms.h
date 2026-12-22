// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef STD_TRANSFORMS_H
#define STD_TRANSFORMS_H

#include <stdbool.h>

#include "dds/router/plugin.h"

extern const dds_router_transform_ops_t topic_rename_ops;
extern const dds_router_transform_ops_t partition_ops;
extern const dds_router_transform_ops_t qos_ops;

/** @brief Checks that all \1 to \9 in the replacement have a corresponding '*' in the pattern, logs an error if not */
dds_return_t check_replacement (const dds_router_params_t *params, const char *pattern, const char *replacement);

/**
 * @brief Replaces a string if it matches a pattern
 *
 * @param[in] pattern      '*' matches any sequence of characters and '?' any single one
 * @param[in] replacement  \1 to \9 are replaced with what the first to ninth '*' matched
 * @param[in] str          the string
 *
 * @returns the replacement, to be freed with dds_free, or NULL if it doesn't match
 */
char *replace_pattern (const char *pattern, const char *replacement, const char *str);

/** @brief Returns the concatenation of three strings, to be freed with dds_free */
char *concat (const char *a, const char *b, const char *c);

#endif /* STD_TRANSFORMS_H */
