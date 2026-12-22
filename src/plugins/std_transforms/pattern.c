// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <string.h>

#include "std_transforms.h"

#define MAX_CAPTURES 9

struct capture {
  const char *start;
  size_t len;
};

/* "index" is the number of '*' before this position in the pattern. Each '*' matches as much as
   possible. */
static bool match (const char *pattern, const char *str, struct capture *captures, uint32_t index)
{
  while (*pattern && *pattern != '*')
  {
    if (*str == 0 || (*pattern != '?' && *pattern != *str))
      return false;
    pattern++;
    str++;
  }
  if (*pattern == 0)
    return *str == 0;
  for (size_t len = strlen (str) + 1; len-- > 0; )
  {
    if (match (pattern + 1, str + len, captures, index + 1))
    {
      if (index < MAX_CAPTURES)
        captures[index] = (struct capture) { .start = str, .len = len };
      return true;
    }
  }
  return false;
}

static bool is_reference (const char *str)
{
  return str[0] == '\\' && str[1] >= '1' && str[1] <= '9';
}

dds_return_t check_replacement (const dds_router_params_t *params, const char *pattern, const char *replacement)
{
  int n = 0;
  for (; *pattern; pattern++)
    if (*pattern == '*')
      n++;
  for (; *replacement; replacement++)
    if (is_reference (replacement) && replacement[1] - '0' > n)
      return dds_router_params_error (params, "the replacement refers to a '*' that doesn't exist");
  return DDS_RETCODE_OK;
}

/* Returns the length, dst may be NULL */
static size_t substitute (char *dst, const char *replacement, const struct capture *captures)
{
  size_t len = 0;
  while (*replacement)
  {
    struct capture c = { .start = replacement, .len = 1 };
    if (is_reference (replacement))
    {
      c = captures[replacement[1] - '1'];
      replacement++;
    }
    replacement++;
    if (dst && c.len > 0)
      memcpy (dst + len, c.start, c.len);
    len += c.len;
  }
  return len;
}

char *replace_pattern (const char *pattern, const char *replacement, const char *str)
{
  struct capture captures[MAX_CAPTURES];
  memset (captures, 0, sizeof (captures));
  if (!match (pattern, str, captures, 0))
    return NULL;
  const size_t len = substitute (NULL, replacement, captures);
  char *result = dds_alloc (len + 1);
  (void) substitute (result, replacement, captures);
  result[len] = 0;
  return result;
}

char *concat (const char *a, const char *b, const char *c)
{
  const size_t na = strlen (a), nb = strlen (b), nc = strlen (c);
  char *result = dds_alloc (na + nb + nc + 1);
  memcpy (result, a, na);
  memcpy (result + na, b, nb);
  memcpy (result + na + nb, c, nc + 1);
  return result;
}
