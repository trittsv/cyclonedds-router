// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Example of a processor: combines the status of all robots into a single topic.

     <Plugins>
       <Plugin type="fleet_summary"/>
     </Plugins>
     ...
     <Processors>
       <FleetSummary name="summary" period="1s">
         <Input domains="robot1,robot2" topic="status"/>
         <Output domain="cloud" topic="fleet/summary"/>
       </FleetSummary>
     </Processors>

   A robot no longer counts once it disposes or unregisters its status, or its writer is gone. */

#include <stdbool.h>
#include <stdlib.h>

#include "dds/router/plugin.h"

#include "Fleet.h"

struct robot {
  dds_instance_handle_t writer;
  Fleet_Status status;
};

struct summary {
  dds_router_output_t *output;
  uint32_t n;
  struct robot *robots;
};

static dds_return_t summary_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_return_t rc;
  dds_duration_t period = DDS_SECS (1);
  if ((rc = dds_router_params_check (params, "name period", "Input Output")) != DDS_RETCODE_OK ||
      (rc = dds_router_params_duration (params, "period", &period)) != DDS_RETCODE_OK)
    return rc;
  dds_router_output_t *output = dds_router_processor_output (processor, 0);
  if (output == NULL)
    return dds_router_params_error (params, "requires an \"Output\"");
  if ((rc = dds_router_output_set_type (output, &Fleet_Summary_desc, NULL)) != DDS_RETCODE_OK)
    return rc;
  if (dds_router_processor_set_timer (processor, period) != DDS_RETCODE_OK)
    return dds_router_params_error (params, "\"period\" must be greater than 0");
  struct summary *s = calloc (1, sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  s->output = output;
  *state = s;
  return DDS_RETCODE_OK;
}

static void summary_destroy (void *state)
{
  struct summary *s = state;
  free (s->robots);
  free (s);
}

static void summary_on_sample (void *state, const dds_router_input_t *input, dds_router_sample_t *sample)
{
  struct summary *s = state;
  const void *data;
  (void) input;
  if (dds_router_sample_get (sample, &Fleet_Status_desc, &data) != DDS_RETCODE_OK)
    return; /* a different type */
  const Fleet_Status *status = data;
  const dds_instance_handle_t writer = dds_router_sample_source_writer (sample);
  uint32_t i = 0;
  while (i < s->n && (s->robots[i].writer != writer || s->robots[i].status.robot != status->robot))
    i++;
  if (dds_router_sample_status (sample) != DDS_ROUTER_STATUS_DATA)
  {
    if (i < s->n)
      s->robots[i] = s->robots[--s->n];
    return;
  }
  if (i == s->n)
  {
    struct robot *robots = realloc (s->robots, (s->n + 1) * sizeof (*robots));
    if (robots == NULL)
      return;
    s->robots = robots;
    s->n++;
  }
  s->robots[i] = (struct robot) { .writer = writer, .status = *status };
}

static void summary_on_source_lost (void *state, const dds_router_input_t *input, dds_instance_handle_t writer)
{
  struct summary *s = state;
  (void) input;
  for (uint32_t i = 0; i < s->n; )
  {
    if (s->robots[i].writer == writer)
      s->robots[i] = s->robots[--s->n];
    else
      i++;
  }
}

static void summary_on_timer (void *state)
{
  const struct summary *s = state;
  Fleet_Summary summary = { .robots = s->n, .min_battery = 0 };
  for (uint32_t i = 0; i < s->n; i++)
    if (i == 0 || s->robots[i].status.battery < summary.min_battery)
      summary.min_battery = s->robots[i].status.battery;
  (void) dds_router_output_write (s->output, &summary, DDS_ROUTER_STATUS_DATA);
}

static const dds_router_processor_ops_t summary_ops = {
  .create = summary_create,
  .destroy = summary_destroy,
  .on_sample = summary_on_sample,
  .on_source_lost = summary_on_source_lost,
  .on_timer = summary_on_timer
};

DDS_ROUTER_DECLARE_PLUGIN (fleet_summary);

dds_return_t fleet_summary_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  (void) params;
  if (abi_version != DDS_ROUTER_ABI_VERSION)
    return DDS_RETCODE_UNSUPPORTED;
  return dds_router_register_processor (registry, "FleetSummary", &summary_ops, sizeof (summary_ops));
}
