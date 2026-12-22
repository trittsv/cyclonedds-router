// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <stdio.h>
#include <string.h>

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/process.h"
#include "dds/ddsrt/string.h"

#include "TestIdl.h"
#include "TestIdlKeylist.h"
#include "dds__router_idl.h"
#include "dds__router_type.h"
#include "test_common.h"

static void check_types (const char *file, uint32_t n, const dds_topic_descriptor_t * const *descs)
{
  const dds_entity_t pp = test_create_participant (1);
  struct dds__router_idl_types types;
  dds_return_t rc = dds__router_idl_load (&types, file);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  CU_ASSERT_EQ_FATAL (types.n, n);
  for (uint32_t i = 0; i < n; i++)
  {
    const struct dds__router_idl_type *type = &types.types[i];
    const dds_topic_descriptor_t *expected = descs[i];
    CU_ASSERT_STREQ_FATAL (type->name, expected->m_typename);
    /* includes the hashes of the types, hence everything in them is the same */
    CU_ASSERT_EQ_FATAL (type->type_info_size, expected->type_information.sz);
    CU_ASSERT_EQ_FATAL (memcmp (type->type_info, expected->type_information.data, type->type_info_size), 0);
    CU_ASSERT_EQ_FATAL (type->type_map_size, expected->type_mapping.sz);
    CU_ASSERT_EQ_FATAL (memcmp (type->type_map, expected->type_mapping.data, type->type_map_size), 0);

    dds_topic_descriptor_t *desc = dds__router_idl_create_descriptor (pp, type);
    CU_ASSERT_NEQ_FATAL (desc, NULL);
    CU_ASSERT_STREQ_FATAL (desc->m_typename, expected->m_typename);
    CU_ASSERT_EQ_FATAL (desc->m_size, expected->m_size);
    CU_ASSERT_EQ_FATAL (desc->m_align, expected->m_align);
    CU_ASSERT_EQ_FATAL (desc->m_nkeys, expected->m_nkeys);
    struct dds__router_type *a = dds__router_type_new (desc), *b = dds__router_type_new (expected);
    const uint32_t fixed_key = DDS_TOPIC_FIXED_KEY | DDS_TOPIC_FIXED_KEY_XCDR2 | DDS_TOPIC_FIXED_KEY_XCDR2_KEYHASH;
    CU_ASSERT_FATAL (a != NULL && b != NULL);
    CU_ASSERT_EQ_FATAL (a->cdr.flagset & fixed_key, b->cdr.flagset & fixed_key);
    dds__router_type_free (a);
    dds__router_type_free (b);
    dds_return_t ret = dds_delete_topic_descriptor (desc);
    CU_ASSERT_EQ_FATAL (ret, DDS_RETCODE_OK);
  }
  dds__router_idl_types_fini (&types);
}

/* The result is the same as that of idlc */
CU_Test (router_idl, types, .fini = test_fini)
{
  static const dds_topic_descriptor_t * const descs[] = {
    &TestIdl_Base_desc, &TestIdl_Derived_desc, &TestIdl_Mutable_desc, &TestIdl_Choice_desc, &TestIdl_Nested_desc, &TestIdl_Tree_desc
  };
  check_types (TEST_IDL_DIR "/TestIdl.idl", sizeof (descs) / sizeof (descs[0]), descs);
}

CU_Test (router_idl, keylist, .fini = test_fini)
{
  /* with a #pragma keylist only the types that have one can be used for a topic */
  static const dds_topic_descriptor_t * const descs[] = { &TestIdlKeylist_Outer_desc };
  check_types (TEST_IDL_DIR "/TestIdlKeylist.idl", 1, descs);
}

static char last_error[1024];

static void log_error (void *arg, const dds_log_data_t *data)
{
  (void) arg;
  (void) snprintf (last_error, sizeof (last_error), "%.*s", (int) data->size, data->message);
}

/* Loads a file with these contents */
static dds_return_t load (struct dds__router_idl_types *types, const char *contents)
{
  char *name;
  (void) ddsrt_asprintf (&name, "router_test_%d.idl", (int) ddsrt_getpid ());
  FILE *fp = fopen (name, "wb");
  CU_ASSERT_NEQ_FATAL (fp, NULL);
  (void) fputs (contents, fp);
  (void) fclose (fp);
  last_error[0] = 0;
  dds_set_log_sink (log_error, NULL);
  const dds_return_t rc = dds__router_idl_load (types, name);
  dds_set_log_sink (NULL, NULL);
  (void) remove (name);
  ddsrt_free (name);
  return rc;
}

CU_Test (router_idl, preprocessing)
{
  /* each of these has a single type "A" */
  static const char *valid[] = {
    "struct A { long x; };",
    "struct A { long x; };\r\n",
    "\n # ifndef G // comment\r\n#define G /* comment */\r\nstruct A { long x; };\r\n#endif\r\n",
    "#pragma once\n#ifndef G\n#define G\nstruct A { long x; };\n#endif",
    "/*\n#define X\n*/ struct A { long x; }; /**/ // /*\n",
    "const string s = \"\\\"/*\";\nconst char c = '\"';\n#pragma once\nstruct A { long x; };",
    /* output of a preprocessor */
    "# 1 \"/a/b.idl\"\n\n# 1 \"/a/c.idl\" 1 \"c.idl\"\nstruct A { long x; };\n# 2 \"/a/b.idl\" 2\n",
    "#line 5 \"b.idl\"\nstruct A { long x; };"
  };
  /* the errors that aren't found by the library, "" for those that are */
  static const struct { const char *contents, *error; } invalid[] = {
    { "struct A { long x; }", "" },
    { "struct A { B x; };", "" },
    { "struct A;", "" },
    { "#define X 1\nstruct A { long x; };", "" },
    { "#ifdef X\nstruct A { long x; };\n#endif", "" },
    { "#ifndef X\nstruct A { long x; };\n#endif", "" },
    { "#ifndef X\n#define Y\nstruct A { long x; };\n#endif", "" },
    { "#ifndef X\n#define X 1\nstruct A { long x; };\n#endif", "" },
    { "#ifndef X\n#define X\nstruct A { long x; };\n#endif\n#endif", "" },
    { "#ifndef X\n#define X\n#ifndef Y\nstruct A { long x; };\n#endif\n#endif", "" },
    { "struct A { @key long x; };\n#pragma keylist A x", "" },
    { "\n#include \"nonexistent.idl\"", ".idl:2: can't find \"nonexistent.idl\"" },
    { "#include", ".idl:1: invalid #include" },
    { "#include \"x", ".idl:1: invalid #include" }
  };
  struct dds__router_idl_types types;
  dds_return_t rc;
  for (size_t i = 0; i < sizeof (valid) / sizeof (valid[0]); i++)
  {
    rc = load (&types, valid[i]);
    if (rc != DDS_RETCODE_OK)
      printf ("failed: %s\n", valid[i]);
    CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
    CU_ASSERT_EQ_FATAL (types.n, 1);
    CU_ASSERT_STREQ_FATAL (types.types[0].name, "A");
    dds__router_idl_types_fini (&types);
  }
  for (size_t i = 0; i < sizeof (invalid) / sizeof (invalid[0]); i++)
  {
    rc = load (&types, invalid[i].contents);
    if (rc == DDS_RETCODE_OK || strstr (last_error, invalid[i].error) == NULL)
      printf ("expected \"%s\" for %s, got \"%s\"\n", invalid[i].error, invalid[i].contents, last_error);
    CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_BAD_PARAMETER);
    CU_ASSERT_FATAL (strstr (last_error, invalid[i].error) != NULL);
  }
  rc = dds__router_idl_load (&types, "nonexistent.idl");
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_BAD_PARAMETER);
}
