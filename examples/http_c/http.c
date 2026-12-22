// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* Example of connecting the router to something other than DDS, in both directions:

     <Plugins>
       <Plugin type="http"/>
     </Plugins>
     ...
     <Processors>
       <!-- sends each sample as a POST request -->
       <HttpSink name="upload" url="http://localhost:8080/measurements" queue="100">
         <Input domains="station" topic="measurement"/>
       </HttpSink>
       <!-- gets samples by a GET request and writes these -->
       <HttpSource name="download" url="http://localhost:8080/setpoints" period="1s">
         <Output domain="station" topic="setpoint"/>
       </HttpSource>
     </Processors>

   The body of a request has one sample, that of a response any number of these, one per line:

     {"sensor": 1, "value": 20.5}

   Waiting for the server is done by a thread of the plugin, so neither the inputs nor any routes are
   affected if the server is slow or unavailable. In that case the sink retries, and discards the oldest
   samples once its queue is full. A sample can arrive twice if the connection is lost before the response.

   The JSON is only handled in the simplest possible way, use a library for anything more than this. */

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>

#include "dds/ddsrt/log.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/threads.h"
#include "dds/ddsrt/time.h"
#include "dds/router/plugin.h"

#include "Station.h"

#define RETRY_INTERVAL DDS_SECS (1)
#define REQUEST_TIMEOUT_MS 10000L
#define MAX_RESPONSE (64u * 1024u)

/*** connection: a thread that sends requests ***/

struct connection {
  const char *name; /* of the processor, for messages */
  const char *url;
  bool started;
  bool failed; /* the last request did */
  CURL *curl;
  ddsrt_thread_t thread;
  ddsrt_mutex_t lock;
  ddsrt_cond_wctime_t cond;
  bool stop; /* protected by the lock, like everything that the sink and source share with the thread */
};

struct response {
  char *text;
  size_t size;
};

static dds_return_t connection_init (struct connection *c, const dds_router_params_t *params)
{
  c->name = dds_router_params_attr (params, "name");
  c->url = dds_router_params_attr (params, "url");
  if (c->url == NULL || (strncmp (c->url, "http://", 7) != 0 && strncmp (c->url, "https://", 8) != 0))
    return dds_router_params_error (params, "requires an attribute \"url\" that starts with http:// or https://");
  ddsrt_mutex_init (&c->lock);
  ddsrt_cond_wctime_init (&c->cond);
  return DDS_RETCODE_OK;
}

static dds_return_t connection_start (struct connection *c, ddsrt_thread_routine_t function, void *arg)
{
  ddsrt_threadattr_t attr;
  /* counts how often it is called */
  if (curl_global_init (CURL_GLOBAL_DEFAULT) != CURLE_OK)
    return DDS_RETCODE_ERROR;
  if ((c->curl = curl_easy_init ()) == NULL)
  {
    curl_global_cleanup ();
    return DDS_RETCODE_OUT_OF_RESOURCES;
  }
  ddsrt_threadattr_init (&attr);
  const dds_return_t rc = ddsrt_thread_create (&c->thread, "http", &attr, function, arg);
  c->started = (rc == DDS_RETCODE_OK);
  return rc;
}

static void connection_fini (struct connection *c)
{
  if (c->started)
  {
    ddsrt_mutex_lock (&c->lock);
    c->stop = true;
    ddsrt_cond_wctime_signal (&c->cond);
    ddsrt_mutex_unlock (&c->lock);
    (void) ddsrt_thread_join (c->thread, NULL);
  }
  if (c->curl)
  {
    curl_easy_cleanup (c->curl);
    curl_global_cleanup ();
  }
  ddsrt_cond_wctime_destroy (&c->cond);
  ddsrt_mutex_destroy (&c->lock);
}

/* The lock must be held, returns early if the thread has to stop */
static void connection_wait (struct connection *c, dds_duration_t duration)
{
  const ddsrt_wctime_t until = { dds_time () + duration };
  while (!c->stop && ddsrt_cond_wctime_waituntil (&c->cond, &c->lock, until))
    ;
}

static size_t on_response (char *data, size_t size, size_t n, void *arg)
{
  struct response *r = arg;
  if (r->size + n > MAX_RESPONSE)
    return 0; /* fails the request */
  char *text = realloc (r->text, r->size + n + 1);
  if (text == NULL)
    return 0;
  (void) size; /* always 1 */
  memcpy (text + r->size, data, n);
  r->text = text;
  r->size += n;
  r->text[r->size] = 0;
  return n;
}

/* Called by curl at least once per second, a value other than 0 aborts the request */
static int on_progress (void *arg, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow)
{
  struct connection *c = arg;
  (void) dltotal;
  (void) dlnow;
  (void) ultotal;
  (void) ulnow;
  ddsrt_mutex_lock (&c->lock);
  const bool stop = c->stop;
  ddsrt_mutex_unlock (&c->lock);
  return stop;
}

/* Sends a POST request if there is a body, else a GET request. Returns the HTTP status, 0 if there is no
   response. Must not be called with the lock held. */
static long connection_request (struct connection *c, const char *body, struct response *response)
{
  char error[CURL_ERROR_SIZE] = "";
  long status = 0;
  struct curl_slist *headers = curl_slist_append (NULL, "Content-Type: application/json");
  curl_easy_reset (c->curl); /* keeps the connection */
  (void) curl_easy_setopt (c->curl, CURLOPT_URL, c->url);
  (void) curl_easy_setopt (c->curl, CURLOPT_NOSIGNAL, 1L);
  (void) curl_easy_setopt (c->curl, CURLOPT_TIMEOUT_MS, REQUEST_TIMEOUT_MS);
  (void) curl_easy_setopt (c->curl, CURLOPT_ERRORBUFFER, error);
  (void) curl_easy_setopt (c->curl, CURLOPT_NOPROGRESS, 0L);
  (void) curl_easy_setopt (c->curl, CURLOPT_XFERINFOFUNCTION, on_progress);
  (void) curl_easy_setopt (c->curl, CURLOPT_XFERINFODATA, c);
  (void) curl_easy_setopt (c->curl, CURLOPT_WRITEFUNCTION, on_response);
  (void) curl_easy_setopt (c->curl, CURLOPT_WRITEDATA, response);
  if (body)
  {
    (void) curl_easy_setopt (c->curl, CURLOPT_HTTPHEADER, headers);
    (void) curl_easy_setopt (c->curl, CURLOPT_POSTFIELDS, body);
  }
  const CURLcode rc = curl_easy_perform (c->curl);
  if (rc == CURLE_OK)
    (void) curl_easy_getinfo (c->curl, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all (headers);

  const bool failed = (status < 200 || status >= 300);
  if (failed && !c->failed && rc != CURLE_ABORTED_BY_CALLBACK)
  {
    /* only the first one, it could go on for a long time */
    if (rc == CURLE_OK)
      DDS_WARNING ("%s: %s responds with status %ld\n", c->name, c->url, status);
    else
      DDS_WARNING ("%s: request to %s failed: %s\n", c->name, c->url, *error ? error : curl_easy_strerror (rc));
  }
  c->failed = failed;
  return status;
}

/*** sink ***/

struct sink {
  struct connection connection; /* must be the first */
  uint32_t size, first, n;
  Station_Measurement *queue; /* ring buffer */
};

static void sink_destroy (void *state)
{
  struct sink *s = state;
  connection_fini (&s->connection);
  free (s->queue);
  free (s);
}

static dds_return_t sink_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_return_t rc;
  (void) processor;
  if ((rc = dds_router_params_check (params, "name url queue", "Input")) != DDS_RETCODE_OK)
    return rc;
  const char *queue = dds_router_params_attr (params, "queue");
  char *end = NULL;
  const long size = queue ? strtol (queue, &end, 10) : 100;
  if (size < 1 || size > 1000000 || (end && *end != 0))
    return dds_router_params_error (params, "\"queue\" must be a number from 1 to 1000000");
  struct sink *s = calloc (1, sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  if ((rc = connection_init (&s->connection, params)) != DDS_RETCODE_OK)
  {
    free (s);
    return rc;
  }
  s->size = (uint32_t) size;
  if ((s->queue = calloc (s->size, sizeof (*s->queue))) == NULL)
  {
    sink_destroy (s);
    return DDS_RETCODE_OUT_OF_RESOURCES;
  }
  *state = s;
  return DDS_RETCODE_OK;
}

static uint32_t sink_thread (void *arg)
{
  struct sink *s = arg;
  struct connection *c = &s->connection;
  ddsrt_mutex_lock (&c->lock);
  while (!c->stop)
  {
    if (s->n == 0)
    {
      ddsrt_cond_wctime_wait (&c->cond, &c->lock);
      continue;
    }
    const Station_Measurement m = s->queue[s->first];
    s->first = (s->first + 1) % s->size;
    s->n--;
    char body[128];
    (void) snprintf (body, sizeof (body), "{\"sensor\": %" PRIu32 ", \"value\": %.17g}", m.sensor, m.value);
    while (!c->stop)
    {
      ddsrt_mutex_unlock (&c->lock);
      struct response response = { NULL, 0 };
      const long status = connection_request (c, body, &response);
      free (response.text);
      ddsrt_mutex_lock (&c->lock);
      /* sending it again only makes sense if the request itself isn't the problem */
      if (status > 0 && status < 500)
        break;
      connection_wait (c, RETRY_INTERVAL);
    }
  }
  ddsrt_mutex_unlock (&c->lock);
  return 0;
}

static dds_return_t sink_start (void *state)
{
  struct sink *s = state;
  return connection_start (&s->connection, sink_thread, s);
}

static void sink_on_sample (void *state, const dds_router_input_t *input, dds_router_sample_t *sample)
{
  struct sink *s = state;
  struct connection *c = &s->connection;
  const void *data;
  (void) input;
  if (!(dds_router_sample_status (sample) & DDS_ROUTER_STATUS_DATA) ||
      dds_router_sample_get (sample, &Station_Measurement_desc, &data) != DDS_RETCODE_OK)
    return; /* only a dispose or unregister, or a different type */
  const Station_Measurement *m = data;
  if (!isfinite (m->value))
    return; /* JSON has no representation for it */
  ddsrt_mutex_lock (&c->lock);
  if (s->n == s->size)
  {
    s->first = (s->first + 1) % s->size;
    s->n--;
  }
  s->queue[(s->first + s->n++) % s->size] = *m;
  ddsrt_cond_wctime_signal (&c->cond);
  ddsrt_mutex_unlock (&c->lock);
}

static const dds_router_processor_ops_t sink_ops = {
  .create = sink_create,
  .destroy = sink_destroy,
  .start = sink_start,
  .on_sample = sink_on_sample
};

/*** source ***/

struct source {
  struct connection connection; /* must be the first */
  dds_router_processor_t *processor;
  dds_router_output_t *output;
  dds_duration_t period;
  char *received; /* NULL if there is nothing to write */
};

static dds_return_t source_create (const dds_router_params_t *params, dds_router_processor_t *processor, void **state)
{
  dds_return_t rc;
  dds_duration_t period = DDS_SECS (1);
  if ((rc = dds_router_params_check (params, "name url period", "Output")) != DDS_RETCODE_OK ||
      (rc = dds_router_params_duration (params, "period", &period)) != DDS_RETCODE_OK)
    return rc;
  if (period <= 0 || period == DDS_INFINITY)
    return dds_router_params_error (params, "\"period\" must be greater than 0 and finite");
  dds_router_output_t *output = dds_router_processor_output (processor, 0);
  if (output == NULL)
    return dds_router_params_error (params, "requires an \"Output\"");
  if ((rc = dds_router_output_set_type (output, &Station_Measurement_desc, NULL)) != DDS_RETCODE_OK)
    return rc;
  struct source *s = calloc (1, sizeof (*s));
  if (s == NULL)
    return DDS_RETCODE_OUT_OF_RESOURCES;
  if ((rc = connection_init (&s->connection, params)) != DDS_RETCODE_OK)
  {
    free (s);
    return rc;
  }
  s->processor = processor;
  s->output = output;
  s->period = period;
  *state = s;
  return DDS_RETCODE_OK;
}

static void source_destroy (void *state)
{
  struct source *s = state;
  connection_fini (&s->connection);
  free (s->received);
  free (s);
}

static uint32_t source_thread (void *arg)
{
  struct source *s = arg;
  struct connection *c = &s->connection;
  ddsrt_mutex_lock (&c->lock);
  while (!c->stop)
  {
    /* if writing the data takes long there is no point in getting more */
    if (s->received == NULL)
    {
      ddsrt_mutex_unlock (&c->lock);
      struct response response = { NULL, 0 };
      const long status = connection_request (c, NULL, &response);
      ddsrt_mutex_lock (&c->lock);
      if (status == 200 && response.text)
      {
        s->received = response.text;
        dds_router_processor_wake (s->processor);
      }
      else
        free (response.text);
    }
    connection_wait (c, s->period);
  }
  ddsrt_mutex_unlock (&c->lock);
  return 0;
}

static dds_return_t source_start (void *state)
{
  struct source *s = state;
  return connection_start (&s->connection, source_thread, s);
}

static void source_on_wake (void *state)
{
  struct source *s = state;
  ddsrt_mutex_lock (&s->connection.lock);
  char *received = s->received;
  s->received = NULL;
  ddsrt_mutex_unlock (&s->connection.lock);
  /* writing can block, so it must be done without the lock */
  for (const char *line = received; line && *line; )
  {
    Station_Measurement m;
    int len = -1;
    if (sscanf (line, " { \"sensor\" : %" SCNu32 " , \"value\" : %lf } %n", &m.sensor, &m.value, &len) != 2 || len < 0)
    {
      if (line[strspn (line, " \t\r\n")] != 0)
        DDS_WARNING ("%s: response of %s is invalid\n", s->connection.name, s->connection.url);
      break;
    }
    (void) dds_router_output_write (s->output, &m, DDS_ROUTER_STATUS_DATA);
    line += len;
  }
  free (received);
}

static const dds_router_processor_ops_t source_ops = {
  .create = source_create,
  .destroy = source_destroy,
  .start = source_start,
  .on_wake = source_on_wake
};

DDS_ROUTER_DECLARE_PLUGIN (http);

dds_return_t http_create_router_plugin (dds_router_registry_t *registry, uint32_t abi_version, const dds_router_params_t *params)
{
  dds_return_t rc;
  (void) params;
  if (abi_version != DDS_ROUTER_ABI_VERSION)
    return DDS_RETCODE_UNSUPPORTED;
  if ((rc = dds_router_register_processor (registry, "HttpSink", &sink_ops, sizeof (sink_ops))) != DDS_RETCODE_OK)
    return rc;
  return dds_router_register_processor (registry, "HttpSource", &source_ops, sizeof (source_ops));
}
