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
#include <stdio.h>
#include <string.h>

#include "dds/ddsi/ddsi_typelib.h"
#include "dds/ddsi/ddsi_typewrap.h"
#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/string.h"
#include "idl/descriptor_type_meta.h"
#include "idl/file.h"
#include "idl/heap.h"
#include "idl/print.h"
#include "idl/processor.h"

#include "dds__router_idl.h"

/*** preprocessing ***/

struct source {
  const char *root; /* name of the outermost file */
  char *text;
  size_t len, size;
  uint32_t n_files;
  char **files; /* full paths of those already included */
};

enum guard {
  GUARD_POSSIBLE, /* no directive so far */
  GUARD_IFNDEF,   /* the #define has to follow */
  GUARD_OPEN,
  GUARD_NONE      /* there is none, or it is closed */
};

static void append (struct source *s, const char *str, size_t n)
{
  if (s->len + n + 1 > s->size)
  {
    s->size = 2 * (s->len + n + 1);
    s->text = ddsrt_realloc (s->text, s->size);
  }
  memcpy (s->text + s->len, str, n);
  s->len += n;
  s->text[s->len] = 0;
}

/* For errors to refer to the right file and line */
static void append_line_marker (struct source *s, const char *file, int line)
{
  char number[32];
  (void) snprintf (number, sizeof (number), "# %d \"", line);
  append (s, number, strlen (number));
  for (; *file; file++)
  {
    if (*file == '\\' || *file == '"')
      append (s, "\\", 1);
    append (s, file, 1);
  }
  append (s, "\"\n", 2);
}

/* Length of the directory in a path, including the separator */
static size_t dir_length (const char *path)
{
  size_t len = strlen (path);
  while (len > 0 && !idl_isseparator (path[len - 1]))
    len--;
  return len;
}

/* Returns NULL if it doesn't exist */
static char *full_path (const char *path)
{
  char *full;
  if (idl_normalize_path (path, &full) != IDL_RETCODE_OK)
    return NULL;
  char *copy = ddsrt_strdup (full);
  idl_free (full);
  return copy;
}

char *dds__router_idl_path (const char *base, const char *file)
{
  char *path;
  if (idl_isabsolute (file))
    return ddsrt_strdup (file);
  (void) ddsrt_asprintf (&path, "%.*s%s", (int) dir_length (base), base, file);
  return path;
}

static char *read_file (const char *file)
{
  DDSRT_WARNING_MSVC_OFF (4996);
  FILE *fp = fopen (file, "rb");
  DDSRT_WARNING_MSVC_ON (4996);
  if (fp == NULL)
    return NULL;
  size_t len = 0, size = 4096, n;
  char *text = ddsrt_malloc (size);
  while ((n = fread (text + len, 1, size - len - 1, fp)) > 0)
  {
    len += n;
    if (size - len == 1)
      text = ddsrt_realloc (text, size *= 2);
  }
  text[len] = 0;
  const bool ok = !ferror (fp);
  (void) fclose (fp);
  if (ok)
    return text;
  ddsrt_free (text);
  return NULL;
}

static const char *skip_space (const char *str)
{
  return str + strspn (str, " \t\r");
}

/* Whether the next word is the expected one, if so it is skipped */
static bool skip_word (const char **str, const char *word, size_t len)
{
  static const char *chars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789";
  if (len == 0 || strspn (*str, chars) != len || memcmp (*str, word, len) != 0)
    return false;
  *str = skip_space (*str + len);
  return true;
}

/* Returns whether the line ends in a comment, given whether it starts in one */
static bool scan_comment (const char *line, bool in_comment)
{
  char quote = 0;
  for (; *line; line++)
  {
    if (in_comment)
    {
      if (line[0] == '*' && line[1] == '/')
      {
        in_comment = false;
        line++;
      }
    }
    else if (quote)
    {
      if (*line == '\\' && line[1])
        line++;
      else if (*line == quote)
        quote = 0;
    }
    else if (*line == '"' || *line == '\'')
      quote = *line;
    else if (line[0] == '/' && line[1] == '/')
      return false;
    else if (line[0] == '/' && line[1] == '*')
    {
      in_comment = true;
      line++;
    }
  }
  return in_comment;
}

static bool add_file (struct source *s, const char *file, const char *path);

/* The name can be relative to the file it is in or to the outermost one */
static bool add_include (struct source *s, const char *file, int line, const char *str)
{
  const char *end = (*str == '"') ? strchr (str + 1, '"') : (*str == '<') ? strchr (str + 1, '>') : NULL;
  if (end == NULL)
  {
    DDS_ERROR ("%s:%d: invalid #include\n", file, line);
    return false;
  }
  const char *dirs[] = { file, s->root };
  char *name = ddsrt_strndup (str + 1, (size_t) (end - str - 1)), *included = NULL, *path = NULL;
  for (size_t i = 0; path == NULL && i < sizeof (dirs) / sizeof (dirs[0]); i++)
  {
    ddsrt_free (included);
    path = full_path (included = dds__router_idl_path (dirs[i], name));
  }
  bool ok = (path != NULL);
  if (ok)
    ok = add_file (s, included, path);
  else
    DDS_ERROR ("%s:%d: can't find \"%s\"\n", file, line, name);
  ddsrt_free (path);
  ddsrt_free (included);
  ddsrt_free (name);
  return ok;
}

/* Handles a line starting with a '#'. Each directive is replaced by an empty line, except for those that
   the library knows. These include reporting an error for any others. */
static bool add_directive (struct source *s, const char *file, int line, const char *text, enum guard *guard, char **guard_name)
{
  const char *str = skip_space (skip_space (text) + 1);
  if (skip_word (&str, "include", 7))
  {
    if (*guard != GUARD_OPEN)
      *guard = GUARD_NONE;
    if (!add_include (s, file, line, str))
      return false;
    append_line_marker (s, file, line);
  }
  else if (skip_word (&str, "pragma", 6) && skip_word (&str, "once", 4))
    ; /* no file is included more than once */
  else if (*guard == GUARD_POSSIBLE && skip_word (&str, "ifndef", 6))
  {
    *guard = GUARD_IFNDEF;
    *guard_name = ddsrt_strndup (str, strcspn (str, " \t\r/"));
  }
  else if (*guard == GUARD_IFNDEF && skip_word (&str, "define", 6) && skip_word (&str, *guard_name, strlen (*guard_name)) && (*str == 0 || *str == '/'))
    *guard = GUARD_OPEN;
  else if (*guard == GUARD_OPEN && skip_word (&str, "endif", 5))
    *guard = GUARD_NONE;
  else
  {
    if (*guard != GUARD_OPEN)
      *guard = GUARD_NONE;
    /* The output of a preprocessor can have flags after the name of the file that only make sense if
       the library knows about the nesting of files */
    const char *quote = strchr (text, '"'), *end = quote ? strchr (quote + 1, '"') : NULL;
    const bool marker = (*str >= '0' && *str <= '9') || skip_word (&str, "line", 4);
    append (s, text, (marker && end) ? (size_t) (end + 1 - text) : strlen (text));
  }
  return true;
}

static bool add_file (struct source *s, const char *file, const char *path)
{
  for (uint32_t i = 0; i < s->n_files; i++)
    if (strcmp (s->files[i], path) == 0)
      return true;
  s->files = ddsrt_realloc (s->files, (s->n_files + 1) * sizeof (*s->files));
  s->files[s->n_files++] = ddsrt_strdup (path);
  char *text = read_file (path);
  if (text == NULL)
  {
    DDS_ERROR ("%s: can't read file\n", file);
    return false;
  }

  char *cursor = text, *line, *guard_name = NULL;
  enum guard guard = GUARD_POSSIBLE;
  bool ok = true, in_comment = false;
  append_line_marker (s, file, 1);
  for (int n = 1; ok && (line = ddsrt_strsep (&cursor, "\n")) != NULL; n++)
  {
    if (!in_comment && *skip_space (line) == '#')
      ok = add_directive (s, file, n, line, &guard, &guard_name);
    else
    {
      in_comment = scan_comment (line, in_comment);
      append (s, line, strlen (line));
    }
    append (s, "\n", 1);
  }
  ddsrt_free (guard_name);
  ddsrt_free (text);
  return ok;
}

/*** types ***/

static idl_retcode_t add_type (const idl_pstate_t *pstate, const bool revisit, const idl_path_t *path, const void *node, void *varg)
{
  struct dds__router_idl_types *types = varg;
  idl_typeinfo_typemap_t meta;
  char *name;
  (void) revisit;
  (void) path;
  if (!idl_is_topic (node, (pstate->config.flags & IDL_FLAG_KEYLIST) != 0))
    return IDL_VISIT_DONT_RECURSE;
  if (IDL_PRINT (&name, print_scoped_name, node) < 0)
    return IDL_RETCODE_NO_MEMORY;
  const idl_retcode_t rc = generate_type_meta_ser (pstate, node, &meta);
  if (rc != IDL_RETCODE_OK)
  {
    idl_error (pstate, idl_location (node), "Type '%s' is not supported", name);
    idl_free (name);
    return rc;
  }
  types->types = ddsrt_realloc (types->types, (types->n + 1) * sizeof (*types->types));
  types->types[types->n++] = (struct dds__router_idl_type) {
    .name = ddsrt_strdup (name),
    .type_info_size = (uint32_t) meta.typeinfo_size,
    .type_map_size = (uint32_t) meta.typemap_size,
    .type_info = ddsrt_memdup (meta.typeinfo, meta.typeinfo_size),
    .type_map = ddsrt_memdup (meta.typemap, meta.typemap_size)
  };
  idl_free (name);
  idl_free (meta.typeinfo);
  idl_free (meta.typemap);
  return IDL_VISIT_DONT_RECURSE;
}

/* Same as what idlc does with its default options */
static bool parse (struct dds__router_idl_types *types, const char *text)
{
  idl_pstate_t *pstate;
  if (idl_create_pstate (IDL_FLAG_EXTENDED_DATA_TYPES | IDL_FLAG_ANONYMOUS_TYPES | IDL_FLAG_ANNOTATIONS, NULL, &pstate) != IDL_RETCODE_OK)
    return false;
  pstate->config.default_extensibility = IDL_FINAL;
  idl_retcode_t rc = idl_parse_string (pstate, text);
  if (rc == IDL_RETCODE_OK && pstate->keylists)
  {
    pstate->config.flags |= IDL_FLAG_KEYLIST;
    if (pstate->annotations)
    {
      idl_error (pstate, NULL, "Both annotations and #pragma keylist are used");
      rc = IDL_RETCODE_SYNTAX_ERROR;
    }
  }
  if (rc == IDL_RETCODE_OK)
  {
    idl_visitor_t visitor;
    memset (&visitor, 0, sizeof (visitor));
    visitor.visit = IDL_STRUCT | IDL_UNION;
    visitor.accept[IDL_ACCEPT_STRUCT] = add_type;
    visitor.accept[IDL_ACCEPT_UNION] = add_type;
    rc = idl_visit (pstate, pstate->root, &visitor, types);
  }
  idl_delete_pstate (pstate);
  return rc == IDL_RETCODE_OK;
}

dds_return_t dds__router_idl_load (struct dds__router_idl_types *types, const char *file)
{
  struct source s;
  memset (&s, 0, sizeof (s));
  memset (types, 0, sizeof (*types));
  s.root = file;
  char *path = full_path (file);
  bool ok = (path != NULL);
  if (!ok)
    DDS_ERROR ("%s: can't find file\n", file);
  ok = ok && add_file (&s, file, path) && parse (types, s.text);
  for (uint32_t i = 0; i < s.n_files; i++)
    ddsrt_free (s.files[i]);
  ddsrt_free (s.files);
  ddsrt_free (s.text);
  ddsrt_free (path);
  if (ok)
    return DDS_RETCODE_OK;
  dds__router_idl_types_fini (types);
  return DDS_RETCODE_BAD_PARAMETER;
}

void dds__router_idl_types_fini (struct dds__router_idl_types *types)
{
  for (uint32_t i = 0; i < types->n; i++)
  {
    ddsrt_free (types->types[i].name);
    ddsrt_free (types->types[i].type_info);
    ddsrt_free (types->types[i].type_map);
  }
  ddsrt_free (types->types);
  memset (types, 0, sizeof (*types));
}

dds_topic_descriptor_t *dds__router_idl_create_descriptor (dds_entity_t participant, const struct dds__router_idl_type *type)
{
  /* Cyclone creates descriptors from types in its type library. The interface for adding types to that is a
     topic, for which it doesn't matter that the descriptor has nothing but the metadata. */
  static const uint32_t ops[] = { DDS_OP_RTS };
  const dds_topic_descriptor_t meta = {
    .m_size = 1, .m_align = 1, .m_flagset = DDS_TOPIC_XTYPES_METADATA, .m_typename = type->name,
    .m_nops = 1, .m_ops = ops, .m_meta = "",
    .type_information = { .data = type->type_info, .sz = type->type_info_size },
    .type_mapping = { .data = type->type_map, .sz = type->type_map_size }
  };
  const dds_entity_t topic = dds_create_topic (participant, &meta, "cyclonedds_router_type", NULL, NULL);
  if (topic < 0)
    return NULL;
  dds_topic_descriptor_t *desc = NULL;
  ddsi_typeinfo_t *type_info = ddsi_typeinfo_deser (type->type_info, type->type_info_size);
  if (type_info)
  {
    if (dds_create_topic_descriptor (DDS_FIND_SCOPE_LOCAL_DOMAIN, participant, type_info, 0, &desc) != DDS_RETCODE_OK)
      desc = NULL;
    ddsi_typeinfo_free (type_info);
  }
  (void) dds_delete (topic);
  return desc;
}
