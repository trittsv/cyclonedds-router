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
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"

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

struct dds_router_registry {
  uint32_t n_libs;
  void **libs;
  uint32_t n_transforms;
  struct transform *transforms;
  uint32_t n_processors;
  struct processor *processors;
  uint32_t n_types;
  const dds_topic_descriptor_t **types;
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
  ddsrt_free (registry->types);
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

const dds_topic_descriptor_t *dds__router_registry_find_type (const struct dds_router_registry *registry, const char *type_name)
{
  for (uint32_t i = 0; i < registry->n_types; i++)
    if (strcmp (registry->types[i]->m_typename, type_name) == 0)
      return registry->types[i];
  return NULL;
}

dds_return_t dds_router_register_type (dds_router_registry_t *registry, const dds_topic_descriptor_t *desc)
{
  if (registry == NULL || desc == NULL)
    return DDS_RETCODE_BAD_PARAMETER;
  if (dds__router_registry_find_type (registry, desc->m_typename))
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
  registry->types = ddsrt_realloc (registry->types, (registry->n_types + 1) * sizeof (*registry->types));
  registry->types[registry->n_types++] = desc;
  return DDS_RETCODE_OK;
}
