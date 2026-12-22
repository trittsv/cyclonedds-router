// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <stdbool.h>
#include <string.h>

#if defined (_WIN32)
#define WIN32_LEAN_AND_MEAN /* no winsock.h, it conflicts with winsock2.h */
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"

#include "dds__router_config.h"
#include "dds__router_idl.h"
#include "dds__router_registry.h"
#include "dds__router_type.h"

struct transform {
  char *name;
  struct dds_router_transform_ops ops;
};

struct processor {
  char *name;
  struct dds_router_processor_ops ops;
};

/* Either from a plugin or from an IDL file */
struct type {
  const char *name;
  const dds_topic_descriptor_t *desc; /* NULL if it is from an IDL file and hasn't been created yet */
  dds_topic_descriptor_t *owned_desc;
  const struct dds__router_idl_type *idl;
};

struct type_map {
  const char *topic; /* pattern */
  const char *type_name;
};

struct dds_router_registry {
  uint32_t n_libs;
  void **libs;
  uint32_t n_transforms;
  struct transform *transforms;
  uint32_t n_processors;
  struct processor *processors;
  uint32_t n_types;
  struct type *types;
  uint32_t n_type_maps;
  struct type_map *type_maps;
  uint32_t n_idl_files;
  struct dds__router_idl_types **idl_files;
};

/*** shared libraries: Cyclone has functions for this, but doesn't export them ***/

#if defined (_WIN32)

#define LIB_PREFIX ""
#define LIB_SUFFIX ".dll"

static void *lib_open (const char *name)
{
  return (void *) LoadLibraryA (name);
}

static void lib_close (void *lib)
{
  (void) FreeLibrary ((HMODULE) lib);
}

static dds_router_create_plugin_fn_t lib_symbol (void *lib, const char *name)
{
  return (dds_router_create_plugin_fn_t) GetProcAddress ((HMODULE) lib, name);
}

static void lib_error (char *buf, size_t size)
{
  (void) snprintf (buf, size, "error %lu", (unsigned long) GetLastError ());
}

#else

#define LIB_PREFIX "lib"
#if defined (__APPLE__)
#define LIB_SUFFIX ".dylib"
#else
#define LIB_SUFFIX ".so"
#endif

static void *lib_open (const char *name)
{
  return dlopen (name, RTLD_NOW | RTLD_LOCAL);
}

static void lib_close (void *lib)
{
  (void) dlclose (lib);
}

static dds_router_create_plugin_fn_t lib_symbol (void *lib, const char *name)
{
  /* ISO C has no conversion from an object to a function pointer */
  dds_router_create_plugin_fn_t fn;
  void *sym = dlsym (lib, name);
  memcpy (&fn, &sym, sizeof (fn));
  return fn;
}

static void lib_error (char *buf, size_t size)
{
  const char *msg = dlerror ();
  (void) ddsrt_strlcpy (buf, msg ? msg : "unknown error", size);
}

#endif

/*** registry ***/

struct dds_router_registry *dds__router_registry_new (void)
{
  return ddsrt_calloc (1, sizeof (struct dds_router_registry));
}

void dds__router_registry_free (struct dds_router_registry *registry)
{
  for (uint32_t i = 0; i < registry->n_transforms; i++)
    ddsrt_free (registry->transforms[i].name);
  ddsrt_free (registry->transforms);
  for (uint32_t i = 0; i < registry->n_processors; i++)
    ddsrt_free (registry->processors[i].name);
  ddsrt_free (registry->processors);
  for (uint32_t i = 0; i < registry->n_types; i++)
    if (registry->types[i].owned_desc)
      (void) dds_delete_topic_descriptor (registry->types[i].owned_desc);
  ddsrt_free (registry->types);
  ddsrt_free (registry->type_maps);
  for (uint32_t i = 0; i < registry->n_idl_files; i++)
  {
    dds__router_idl_types_fini (registry->idl_files[i]);
    ddsrt_free (registry->idl_files[i]);
  }
  ddsrt_free (registry->idl_files);
  for (uint32_t i = 0; i < registry->n_libs; i++)
    lib_close (registry->libs[i]);
  ddsrt_free (registry->libs);
  ddsrt_free (registry);
}

static bool is_identifier (const char *str)
{
  static const char *chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
  return *str != 0 && !(*str >= '0' && *str <= '9') && str[strspn (str, chars)] == 0;
}

dds_return_t dds__router_registry_load (struct dds_router_registry *registry, const struct dds_router_params *params)
{
  const char *type = dds_router_params_attr (params, "type");
  const char *library = dds_router_params_attr (params, "library");
  if (type == NULL || !is_identifier (type))
    return dds_router_params_error (params, "requires an attribute \"type\" that is a valid identifier in C");

  char *lib_name, *symbol, message[512];
  if (library)
    lib_name = ddsrt_strdup (library);
  else
    (void) ddsrt_asprintf (&lib_name, LIB_PREFIX "router_%s" LIB_SUFFIX, type);
  (void) ddsrt_asprintf (&symbol, "%s_create_router_plugin", type);

  dds_return_t rc = DDS_RETCODE_ERROR;
  dds_router_create_plugin_fn_t create;
  void *lib = lib_open (lib_name);
  if (lib == NULL)
  {
    char reason[384];
    lib_error (reason, sizeof (reason));
    (void) snprintf (message, sizeof (message), "can't load plugin \"%s\": %s", type, reason);
    (void) dds_router_params_error (params, message);
  }
  else
  {
    registry->libs = ddsrt_realloc (registry->libs, (registry->n_libs + 1) * sizeof (*registry->libs));
    registry->libs[registry->n_libs++] = lib;
    if ((create = lib_symbol (lib, symbol)) == NULL)
    {
      (void) snprintf (message, sizeof (message), "library \"%s\" has no function \"%s\"", lib_name, symbol);
      (void) dds_router_params_error (params, message);
    }
    else if ((rc = create (registry, DDS_ROUTER_ABI_VERSION, params)) != DDS_RETCODE_OK)
    {
      (void) snprintf (message, sizeof (message), "plugin \"%s\" failed: %s", type, dds_strretcode (rc));
      (void) dds_router_params_error (params, message);
    }
  }
  ddsrt_free (lib_name);
  ddsrt_free (symbol);
  return rc;
}

const struct dds_router_transform_ops *dds__router_registry_find (const struct dds_router_registry *registry, const char *name)
{
  for (uint32_t i = 0; i < registry->n_transforms; i++)
    if (strcmp (registry->transforms[i].name, name) == 0)
      return &registry->transforms[i].ops;
  return NULL;
}

const struct dds_router_processor_ops *dds__router_registry_find_processor (const struct dds_router_registry *registry, const char *name)
{
  for (uint32_t i = 0; i < registry->n_processors; i++)
    if (strcmp (registry->processors[i].name, name) == 0)
      return &registry->processors[i].ops;
  return NULL;
}

static dds_return_t check_component (const struct dds_router_registry *registry, const char *name, bool supported)
{
  if (dds__router_registry_find (registry, name) || dds__router_registry_find_processor (registry, name))
  {
    DDS_ERROR ("there already is a component with name \"%s\"\n", name);
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  }
  if (!supported)
  {
    DDS_ERROR ("component \"%s\" requires a newer version of the router\n", name);
    return DDS_RETCODE_UNSUPPORTED;
  }
  return DDS_RETCODE_OK;
}

/* The plugin may be older than the router, then any new operations are NULL. If it is newer it could
   rely on something that the router doesn't do. */

dds_return_t dds_router_register_transform (dds_router_registry_t *registry, const char *name, const dds_router_transform_ops_t *ops, size_t ops_size)
{
  if (registry == NULL || name == NULL || ops == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  const dds_return_t rc = check_component (registry, name, ops_size <= sizeof (*ops) && !(ops->flags & ~(DDS_ROUTER_MODIFIES | DDS_ROUTER_NEEDS_TYPE)));
  if (rc != DDS_RETCODE_OK)
    return rc;
  registry->transforms = ddsrt_realloc (registry->transforms, (registry->n_transforms + 1) * sizeof (*registry->transforms));
  struct transform *t = &registry->transforms[registry->n_transforms++];
  memset (t, 0, sizeof (*t));
  t->name = ddsrt_strdup (name);
  memcpy (&t->ops, ops, ops_size);
  return DDS_RETCODE_OK;
}

dds_return_t dds_router_register_processor (dds_router_registry_t *registry, const char *name, const dds_router_processor_ops_t *ops, size_t ops_size)
{
  if (registry == NULL || name == NULL || ops == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  const dds_return_t rc = check_component (registry, name, ops_size <= sizeof (*ops) && !(ops->flags & ~DDS_ROUTER_NEEDS_TYPE));
  if (rc != DDS_RETCODE_OK)
    return rc;
  registry->processors = ddsrt_realloc (registry->processors, (registry->n_processors + 1) * sizeof (*registry->processors));
  struct processor *p = &registry->processors[registry->n_processors++];
  memset (p, 0, sizeof (*p));
  p->name = ddsrt_strdup (name);
  memcpy (&p->ops, ops, ops_size);
  return DDS_RETCODE_OK;
}

/*** types ***/

static struct type *find_type (const struct dds_router_registry *registry, const char *name)
{
  for (uint32_t i = 0; i < registry->n_types; i++)
    if (strcmp (registry->types[i].name, name) == 0)
      return &registry->types[i];
  return NULL;
}

static void add_type (struct dds_router_registry *registry, const struct type *type)
{
  registry->types = ddsrt_realloc (registry->types, (registry->n_types + 1) * sizeof (*registry->types));
  registry->types[registry->n_types++] = *type;
}

const dds_topic_descriptor_t *dds__router_registry_find_type (const struct dds_router_registry *registry, const char *topic_name, const char *type_name)
{
  for (uint32_t i = 0; i < registry->n_type_maps; i++)
  {
    if (dds__router_match_pattern (registry->type_maps[i].topic, topic_name))
    {
      type_name = registry->type_maps[i].type_name;
      break;
    }
  }
  const struct type *type = find_type (registry, type_name);
  return type ? type->desc : NULL;
}

dds_return_t dds_router_register_type (dds_router_registry_t *registry, const dds_topic_descriptor_t *desc)
{
  if (registry == NULL || desc == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (find_type (registry, desc->m_typename))
  {
    DDS_ERROR ("there already is a type with name \"%s\"\n", desc->m_typename);
    return DDS_RETCODE_PRECONDITION_NOT_MET;
  }
  struct dds__router_type *type = dds__router_type_new (desc);
  if (type == NULL)
  {
    DDS_ERROR ("type \"%s\" is invalid\n", desc->m_typename);
    return DDS_RETCODE_BAD_PARAMETER;
  }
  dds__router_type_free (type);
  add_type (registry, &(struct type) { .name = desc->m_typename, .desc = desc });
  return DDS_RETCODE_OK;
}

static bool same_type (const struct type *a, const struct dds__router_idl_type *b)
{
  const unsigned char *type_info = a->idl ? a->idl->type_info : a->desc->type_information.data;
  const uint32_t size = a->idl ? a->idl->type_info_size : a->desc->type_information.sz;
  return size == b->type_info_size && memcmp (type_info, b->type_info, size) == 0;
}

static dds_return_t load_idl (struct dds_router_registry *registry, const struct dds_router_params *elem)
{
  dds_return_t rc;
  if ((rc = dds_router_params_check (elem, "file", "")) != DDS_RETCODE_OK)
    return rc;
  const char *file = dds_router_params_attr (elem, "file");
  if (file == NULL || *file == 0)
    return dds_router_params_error (elem, "requires an attribute \"file\"");
  struct dds__router_idl_types *types = ddsrt_malloc (sizeof (*types));
  char *path = dds__router_idl_path (elem->source, file);
  rc = dds__router_idl_load (types, path);
  ddsrt_free (path);
  if (rc != DDS_RETCODE_OK)
  {
    ddsrt_free (types);
    return dds_router_params_error (elem, "invalid file. Only #include and include guards are supported of the preprocessor, for others use the output of \"idlc -E\".");
  }
  registry->idl_files = ddsrt_realloc (registry->idl_files, (registry->n_idl_files + 1) * sizeof (*registry->idl_files));
  registry->idl_files[registry->n_idl_files++] = types;
  for (uint32_t i = 0; i < types->n; i++)
  {
    /* files can include the same one */
    const struct type *existing = find_type (registry, types->types[i].name);
    if (existing == NULL)
      add_type (registry, &(struct type) { .name = types->types[i].name, .idl = &types->types[i] });
    else if (!same_type (existing, &types->types[i]))
    {
      char message[512];
      (void) snprintf (message, sizeof (message), "there already is a different type with name \"%s\"", existing->name);
      return dds_router_params_error (elem, message);
    }
  }
  return DDS_RETCODE_OK;
}

static dds_return_t add_type_map (struct dds_router_registry *registry, const struct dds_router_params *elem)
{
  dds_return_t rc;
  if ((rc = dds_router_params_check (elem, "topic type", "")) != DDS_RETCODE_OK)
    return rc;
  const struct type_map map = { .topic = dds_router_params_attr (elem, "topic"), .type_name = dds_router_params_attr (elem, "type") };
  if (map.topic == NULL || *map.topic == 0 || map.type_name == NULL)
    return dds_router_params_error (elem, "requires attributes \"topic\" and \"type\"");
  if (find_type (registry, map.type_name) == NULL)
  {
    char message[512];
    (void) snprintf (message, sizeof (message), "neither an IDL file nor a plugin contains type \"%s\"", map.type_name);
    return dds_router_params_error (elem, message);
  }
  registry->type_maps = ddsrt_realloc (registry->type_maps, (registry->n_type_maps + 1) * sizeof (*registry->type_maps));
  registry->type_maps[registry->n_type_maps++] = map;
  return DDS_RETCODE_OK;
}

dds_return_t dds__router_registry_add_types (struct dds_router_registry *registry, uint32_t n, struct dds_router_params * const *elems)
{
  dds_return_t rc = DDS_RETCODE_OK;
  for (uint32_t i = 0; rc == DDS_RETCODE_OK && i < n; i++)
    if (strcmp (elems[i]->name, "Idl") == 0)
      rc = load_idl (registry, elems[i]);
  for (uint32_t i = 0; rc == DDS_RETCODE_OK && i < n; i++)
    if (strcmp (elems[i]->name, "TypeMap") == 0)
      rc = add_type_map (registry, elems[i]);
  return rc;
}

dds_return_t dds__router_registry_create_types (struct dds_router_registry *registry, dds_entity_t participant)
{
  for (uint32_t i = 0; i < registry->n_types; i++)
  {
    struct type *type = &registry->types[i];
    if (type->desc)
      continue;
    if ((type->owned_desc = dds__router_idl_create_descriptor (participant, type->idl)) == NULL)
    {
      DDS_ERROR ("type \"%s\" is not supported\n", type->name);
      return DDS_RETCODE_UNSUPPORTED;
    }
    type->desc = type->owned_desc;
  }
  return DDS_RETCODE_OK;
}
