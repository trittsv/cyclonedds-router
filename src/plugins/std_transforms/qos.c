// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "std_transforms.h"

/* <Qos>
     <Reliability kind="reliable" max_blocking_time="100ms"/>
     <Durability kind="transient_local"/>
     <History kind="keep_last" depth="1"/>
     ...
   </Qos>

   Anything that isn't specified remains as it is for the source writer. */

/*** parsing, these return whether the attribute exists, on error rc is set ***/

static bool get_enum (const dds_router_params_t *elem, const char *attr, const char * const *names, int *value, dds_return_t *rc)
{
  const char *str = dds_router_params_attr (elem, attr);
  if (str == NULL)
    return false;
  for (int i = 0; names[i]; i++)
  {
    if (strcmp (names[i], str) == 0)
    {
      *value = i;
      return true;
    }
  }
  *rc = dds_router_params_error (elem, "invalid value");
  return false;
}

static bool get_int (const dds_router_params_t *elem, const char *attr, int32_t min, int32_t *value, dds_return_t *rc)
{
  const char *str = dds_router_params_attr (elem, attr);
  if (str == NULL)
    return false;
  char *end;
  errno = 0;
  const long x = strtol (str, &end, 10);
  if (end == str || *end != 0 || errno != 0 || x < min || x > INT32_MAX)
  {
    *rc = dds_router_params_error (elem, "invalid number");
    return false;
  }
  *value = (int32_t) x;
  return true;
}

/* A number followed by a unit as in the configuration of Cyclone, or "inf" */
static bool get_duration (const dds_router_params_t *elem, const char *attr, dds_duration_t *value, dds_return_t *rc)
{
  static const struct { const char *name; double factor; } units[] = {
    { "ns", 1 }, { "us", 1e3 }, { "ms", 1e6 }, { "s", 1e9 }, { "min", 60e9 }, { "hr", 3600e9 }, { "day", 86400e9 }
  };
  const char *str = dds_router_params_attr (elem, attr);
  if (str == NULL)
    return false;
  if (strcmp (str, "inf") == 0)
  {
    *value = DDS_INFINITY;
    return true;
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
        return true;
      }
    }
  }
  *rc = dds_router_params_error (elem, "invalid duration, use a number and a unit, e.g. \"100ms\", or \"inf\"");
  return false;
}

/*** policies: change the QoS, return an error if the element is invalid ***/

static dds_return_t set_reliability (const dds_router_params_t *elem, dds_qos_t *qos)
{
  static const char *kinds[] = { "best_effort", "reliable", NULL };
  dds_return_t rc = DDS_RETCODE_OK;
  dds_reliability_kind_t kind = DDS_RELIABILITY_RELIABLE;
  dds_duration_t blocking = DDS_MSECS (100);
  int k;
  (void) dds_qget_reliability (qos, &kind, &blocking);
  if (get_enum (elem, "kind", kinds, &k, &rc))
    kind = k ? DDS_RELIABILITY_RELIABLE : DDS_RELIABILITY_BEST_EFFORT;
  (void) get_duration (elem, "max_blocking_time", &blocking, &rc);
  dds_qset_reliability (qos, kind, blocking);
  return rc;
}

static dds_return_t set_durability (const dds_router_params_t *elem, dds_qos_t *qos)
{
  static const char *names[] = { "volatile", "transient_local", "transient", "persistent", NULL };
  static const dds_durability_kind_t kinds[] = { DDS_DURABILITY_VOLATILE, DDS_DURABILITY_TRANSIENT_LOCAL, DDS_DURABILITY_TRANSIENT, DDS_DURABILITY_PERSISTENT };
  dds_return_t rc = DDS_RETCODE_OK;
  int k;
  if (get_enum (elem, "kind", names, &k, &rc))
    dds_qset_durability (qos, kinds[k]);
  return rc;
}

static dds_return_t set_history (const dds_router_params_t *elem, dds_qos_t *qos)
{
  static const char *kinds[] = { "keep_last", "keep_all", NULL };
  dds_return_t rc = DDS_RETCODE_OK;
  dds_history_kind_t kind = DDS_HISTORY_KEEP_LAST;
  int32_t depth = 1;
  int k;
  (void) dds_qget_history (qos, &kind, &depth);
  if (depth < 1)
    depth = 1;
  if (get_enum (elem, "kind", kinds, &k, &rc))
    kind = k ? DDS_HISTORY_KEEP_ALL : DDS_HISTORY_KEEP_LAST;
  (void) get_int (elem, "depth", 1, &depth, &rc);
  dds_qset_history (qos, kind, depth);
  /* What a transient-local writer retains for readers that appear later is subject to a setting of
     its own. Having these differ is rarely intended. */
  dds_qset_durability_service (qos, 0, kind, depth, DDS_LENGTH_UNLIMITED, DDS_LENGTH_UNLIMITED, DDS_LENGTH_UNLIMITED);
  return rc;
}

static dds_return_t set_deadline (const dds_router_params_t *elem, dds_qos_t *qos)
{
  dds_return_t rc = DDS_RETCODE_OK;
  dds_duration_t d;
  if (get_duration (elem, "period", &d, &rc))
    dds_qset_deadline (qos, d);
  return rc;
}

static dds_return_t set_latency_budget (const dds_router_params_t *elem, dds_qos_t *qos)
{
  dds_return_t rc = DDS_RETCODE_OK;
  dds_duration_t d;
  if (get_duration (elem, "duration", &d, &rc))
    dds_qset_latency_budget (qos, d);
  return rc;
}

static dds_return_t set_lifespan (const dds_router_params_t *elem, dds_qos_t *qos)
{
  dds_return_t rc = DDS_RETCODE_OK;
  dds_duration_t d;
  if (get_duration (elem, "duration", &d, &rc))
    dds_qset_lifespan (qos, d);
  return rc;
}

static dds_return_t set_ownership (const dds_router_params_t *elem, dds_qos_t *qos)
{
  static const char *kinds[] = { "shared", "exclusive", NULL };
  dds_return_t rc = DDS_RETCODE_OK;
  int32_t strength;
  int k;
  if (get_enum (elem, "kind", kinds, &k, &rc))
    dds_qset_ownership (qos, k ? DDS_OWNERSHIP_EXCLUSIVE : DDS_OWNERSHIP_SHARED);
  if (get_int (elem, "strength", INT32_MIN, &strength, &rc))
    dds_qset_ownership_strength (qos, strength);
  return rc;
}

static dds_return_t set_transport_priority (const dds_router_params_t *elem, dds_qos_t *qos)
{
  dds_return_t rc = DDS_RETCODE_OK;
  int32_t value;
  if (get_int (elem, "value", INT32_MIN, &value, &rc))
    dds_qset_transport_priority (qos, value);
  return rc;
}

static const struct {
  const char *name;
  const char *attrs;
  dds_return_t (*set) (const dds_router_params_t *elem, dds_qos_t *qos);
} policies[] = {
  { "Reliability", "kind max_blocking_time", set_reliability },
  { "Durability", "kind", set_durability },
  { "History", "kind depth", set_history },
  { "Deadline", "period", set_deadline },
  { "LatencyBudget", "duration", set_latency_budget },
  { "Lifespan", "duration", set_lifespan },
  { "Ownership", "kind strength", set_ownership },
  { "TransportPriority", "value", set_transport_priority }
};

static dds_return_t apply (const dds_router_params_t *params, dds_qos_t *qos)
{
  const dds_router_params_t *elem;
  for (uint32_t i = 0; (elem = dds_router_params_child (params, i)) != NULL; i++)
  {
    for (size_t j = 0; j < sizeof (policies) / sizeof (policies[0]); j++)
    {
      dds_return_t rc;
      if (strcmp (dds_router_params_name (elem), policies[j].name) != 0)
        continue;
      if ((rc = dds_router_params_check (elem, policies[j].attrs, "")) != DDS_RETCODE_OK ||
          (rc = policies[j].set (elem, qos)) != DDS_RETCODE_OK)
        return rc;
    }
  }
  return DDS_RETCODE_OK;
}

static dds_return_t qos_create (const dds_router_params_t *params, void **state)
{
  dds_return_t rc = dds_router_params_check (params, "",
    "Reliability Durability History Deadline LatencyBudget Lifespan Ownership TransportPriority");
  if (rc != DDS_RETCODE_OK)
    return rc;
  /* any error shows by applying it */
  dds_qos_t *qos = dds_create_qos ();
  rc = apply (params, qos);
  dds_delete_qos (qos);
  *state = (void *) params;
  return rc;
}

static dds_router_verdict_t qos_on_endpoint (void *state, dds_router_endpoint_t *endpoint)
{
  (void) apply (state, dds_router_endpoint_qos (endpoint));
  return DDS_ROUTER_PASS;
}

const dds_router_transform_ops_t qos_ops = {
  .flags = DDS_ROUTER_MODIFIES,
  .create = qos_create,
  .on_endpoint = qos_on_endpoint
};
