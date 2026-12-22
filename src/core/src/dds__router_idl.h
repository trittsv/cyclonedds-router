// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#ifndef DDS__ROUTER_IDL_H
#define DDS__ROUTER_IDL_H

#include <stdint.h>

#include "dds/dds.h"

#if defined (__cplusplus)
extern "C" {
#endif

/* Types from IDL files, which are read at run time. All of the work is done by the IDL compiler's library,
   except that the preprocessor isn't part of that. Only what nearly all files need is supported here:
   #include, include guards and #pragma once. */

/* The same metadata that idlc puts in the topic descriptor */
struct dds__router_idl_type {
  char *name;
  uint32_t type_info_size;
  uint32_t type_map_size;
  unsigned char *type_info; /* serialized TypeInformation */
  unsigned char *type_map;  /* serialized TypeMapping */
};

struct dds__router_idl_types {
  uint32_t n;
  struct dds__router_idl_type *types;
};

/** @brief Returns the path of a file that is relative to another one, to be freed with ddsrt_free */
char *dds__router_idl_path (const char *base, const char *file);

/**
 * @brief Gets the types that can be used for a topic from an IDL file and the files it includes
 *
 * Errors in the file are written to stderr by the library.
 *
 * @param[out] types  the types, to be freed with dds__router_idl_types_fini
 * @param[in]  file   name of the file
 *
 * @returns DDS_RETCODE_OK, or DDS_RETCODE_BAD_PARAMETER if it can't be read or is invalid (then there
 *          is nothing to free)
 */
dds_return_t dds__router_idl_load (struct dds__router_idl_types *types, const char *file);

/** @brief Frees the types */
void dds__router_idl_types_fini (struct dds__router_idl_types *types);

/**
 * @brief Creates a topic descriptor
 *
 * @param[in] participant  any participant, only needed for access to the type library of Cyclone
 * @param[in] type         the type
 *
 * @returns the descriptor, to be freed with dds_delete_topic_descriptor, or NULL if Cyclone doesn't
 *          support the type
 */
dds_topic_descriptor_t *dds__router_idl_create_descriptor (dds_entity_t participant, const struct dds__router_idl_type *type);

#if defined (__cplusplus)
}
#endif

#endif /* DDS__ROUTER_IDL_H */
