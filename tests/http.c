// Copyright(c) 2026 Contributors to the Eclipse Foundation
//
// This program and the accompanying materials are made available under the
// terms of the Eclipse Public License v. 2.0 which is available at
// http://www.eclipse.org/legal/epl-2.0, or the Eclipse Distribution License
// v. 1.0 which is available at
// http://www.eclipse.org/org/documents/edl-v10.php.
//
// SPDX-License-Identifier: EPL-2.0 OR BSD-3-Clause

/* The example for connecting the router to something other than DDS, with a small HTTP server */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

#include "dds/ddsrt/heap.h"
#include "dds/ddsrt/io.h"
#include "dds/ddsrt/log.h"
#include "dds/ddsrt/sync.h"
#include "dds/ddsrt/threads.h"
#include "dds/router/router.h"

#include "Station.h"
#include "test_common.h"

/*** server ***/

enum server_mode {
  SERVER_RESPONDS,
  SERVER_HANGS,  /* reads the requests, but doesn't respond */
  SERVER_REFUSES /* connections */
};

struct server {
  int sock;
  int port;
  ddsrt_thread_t thread;
  ddsrt_mutex_t lock;
  enum server_mode mode;
  bool stop;
  const int *statuses; /* for the first requests, terminated by 0, then it is always 200 */
  uint32_t n_requests;
  char log[2048]; /* "<status> <body>;" for each request with a response */
};

static bool server_stopped (struct server *s)
{
  ddsrt_mutex_lock (&s->lock);
  const bool stop = s->stop;
  ddsrt_mutex_unlock (&s->lock);
  return stop;
}

static bool server_readable (struct server *s, int sock)
{
  while (!server_stopped (s))
  {
    fd_set fds;
    FD_ZERO (&fds);
    FD_SET (sock, &fds);
    struct timeval timeout = { .tv_sec = 0, .tv_usec = 20000 };
    if (select (sock + 1, &fds, NULL, NULL, &timeout) > 0)
      return true;
  }
  return false;
}

/* Returns the body, NULL if there is no complete request */
static const char *server_read_request (struct server *s, int conn, char *request, size_t size)
{
  size_t n = 0;
  while (n + 1 < size && server_readable (s, conn))
  {
    const ssize_t r = recv (conn, request + n, size - 1 - n, 0);
    if (r <= 0)
      return NULL;
    n += (size_t) r;
    request[n] = 0;
    const char *body = strstr (request, "\r\n\r\n");
    const char *length = strstr (request, "Content-Length: ");
    if (body && strlen (body + 4) >= (length ? strtoul (length + 16, NULL, 10) : 0))
      return body + 4;
  }
  return NULL;
}

static void server_handle (struct server *s, int conn)
{
  char request[2048], response[512], content[256] = "";
  const char *body = server_read_request (s, conn, request, sizeof (request));
  if (body == NULL)
    return;
  ddsrt_mutex_lock (&s->lock);
  const uint32_t n = s->n_requests++;
  while (s->mode == SERVER_HANGS && !s->stop)
  {
    ddsrt_mutex_unlock (&s->lock);
    dds_sleepfor (DDS_MSECS (10));
    ddsrt_mutex_lock (&s->lock);
    if (s->mode != SERVER_HANGS)
    {
      /* no response to this one */
      ddsrt_mutex_unlock (&s->lock);
      return;
    }
  }
  const int status = (s->statuses && *s->statuses) ? *s->statuses++ : 200;
  const size_t len = strlen (s->log);
  (void) snprintf (s->log + len, sizeof (s->log) - len, "%d %s;", status, body);
  ddsrt_mutex_unlock (&s->lock);
  if (strncmp (request, "GET ", 4) != 0)
    ;
  else if (n % 4 == 0)
    (void) snprintf (content, sizeof (content), "{\"sensor\": 9, \"value\": 1}\nnonsense");
  else if (status != 200)
    (void) snprintf (content, sizeof (content), "{\"sensor\": 1, \"value\": 0.5}");
  else
    (void) snprintf (content, sizeof (content), "{\"sensor\": 2, \"value\": %u}\n{ \"sensor\":3,\"value\":-1e3 }\n", n);
  const int size = snprintf (response, sizeof (response), "HTTP/1.1 %d X\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", status, (int) strlen (content), content);
  (void) send (conn, response, (size_t) size, 0);
}

static uint32_t server_thread (void *arg)
{
  struct server *s = arg;
  while (server_readable (s, s->sock))
  {
    const int conn = accept (s->sock, NULL, NULL);
    if (conn < 0)
      continue;
    server_handle (s, conn);
    (void) close (conn);
  }
  return 0;
}

static void server_listen (struct server *s)
{
  ddsrt_threadattr_t attr;
  const int rc = listen (s->sock, 5);
  CU_ASSERT_EQ_FATAL (rc, 0);
  ddsrt_threadattr_init (&attr);
  const dds_return_t ret = ddsrt_thread_create (&s->thread, "server", &attr, server_thread, s);
  CU_ASSERT_EQ_FATAL (ret, DDS_RETCODE_OK);
}

static void server_init (struct server *s, enum server_mode mode, const int *statuses)
{
  struct sockaddr_in addr;
  socklen_t len = sizeof (addr);
  memset (s, 0, sizeof (*s));
  memset (&addr, 0, sizeof (addr));
  s->mode = mode;
  s->statuses = statuses;
  ddsrt_mutex_init (&s->lock);
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
  s->sock = socket (AF_INET, SOCK_STREAM, 0);
  CU_ASSERT_FATAL (s->sock >= 0);
  int rc = bind (s->sock, (struct sockaddr *) &addr, sizeof (addr));
  CU_ASSERT_EQ_FATAL (rc, 0);
  rc = getsockname (s->sock, (struct sockaddr *) &addr, &len);
  CU_ASSERT_EQ_FATAL (rc, 0);
  s->port = ntohs (addr.sin_port);
  /* the port is reserved, but there are no connections as long as it doesn't listen */
  if (mode != SERVER_REFUSES)
    server_listen (s);
}

static void server_recover (struct server *s)
{
  ddsrt_mutex_lock (&s->lock);
  const enum server_mode mode = s->mode;
  s->mode = SERVER_RESPONDS;
  ddsrt_mutex_unlock (&s->lock);
  if (mode == SERVER_REFUSES)
    server_listen (s);
}

static void server_fini (struct server *s)
{
  ddsrt_mutex_lock (&s->lock);
  s->stop = true;
  ddsrt_mutex_unlock (&s->lock);
  if (s->mode != SERVER_REFUSES)
    (void) ddsrt_thread_join (s->thread, NULL);
  (void) close (s->sock);
  ddsrt_mutex_destroy (&s->lock);
}

struct log_arg {
  struct server *server;
  const char *text;
};

static bool log_contains (void *varg)
{
  const struct log_arg *arg = varg;
  ddsrt_mutex_lock (&arg->server->lock);
  const bool result = strstr (arg->server->log, arg->text) != NULL;
  ddsrt_mutex_unlock (&arg->server->lock);
  return result;
}

static void wait_log (struct server *s, const char *text)
{
  struct log_arg arg = { .server = s, .text = text };
  const bool found = test_wait_until (log_contains, &arg, 2 * TEST_TIMEOUT);
  if (!found)
    printf ("expected \"%s\", got \"%s\"\n", text, s->log);
  CU_ASSERT_FATAL (found);
}

static bool has_request (void *varg)
{
  struct server *s = varg;
  ddsrt_mutex_lock (&s->lock);
  const bool result = s->n_requests > 0;
  ddsrt_mutex_unlock (&s->lock);
  return result;
}

/*** router ***/

static char *create_config (const char *processor)
{
  char *config1 = test_domain_config (1), *config2 = test_domain_config (2), *config;
  (void) ddsrt_asprintf (&config,
    "<CycloneDDSRouter><Plugins><Plugin type=\"http\"/></Plugins>"
    "<Domains><Domain name=\"src\" id=\"101\">%s</Domain><Domain name=\"dst\" id=\"102\">%s</Domain></Domains>"
    "<Routes><Route name=\"r\" from=\"src\" to=\"dst\"/></Routes>"
    "<Processors>%s</Processors></CycloneDDSRouter>", config1, config2, processor);
  ddsrt_free (config1);
  ddsrt_free (config2);
  return config;
}

static dds_router_t *start_router (const char *format, int port)
{
  dds_router_t *router;
  char processor[512];
  (void) snprintf (processor, sizeof (processor), format, port);
  char *config = create_config (processor);
  dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  ddsrt_free (config);
  rc = dds_router_start (router);
  CU_ASSERT_EQ_FATAL (rc, DDS_RETCODE_OK);
  return router;
}

static dds_entity_t create_endpoint (dds_entity_t (*create) (dds_entity_t, dds_entity_t, const dds_qos_t *, const dds_listener_t *), dds_entity_t pp, const char *topic)
{
  dds_qos_t *qos = test_create_qos ();
  const dds_entity_t ep = create (pp, dds_create_topic (pp, &Station_Measurement_desc, topic, NULL, NULL), qos, NULL);
  CU_ASSERT_GT_FATAL (ep, 0);
  dds_delete_qos (qos);
  return ep;
}

static void write_measurement (dds_entity_t wr, uint32_t sensor, double value)
{
  const dds_return_t rc = dds_write (wr, &(Station_Measurement) { .sensor = sensor, .value = value });
  CU_ASSERT_EQ_FATAL (rc, 0);
}

static bool take_measurement (dds_entity_t rd, Station_Measurement *m)
{
  void *sample = m;
  dds_sample_info_t si;
  return dds_take (rd, &sample, &si, 1, 1) == 1 && si.valid_data;
}

#define SINK "<HttpSink name=\"p\" url=\"http://127.0.0.1:%d/x\" queue=\"2\"><Input domains=\"src\" topic=\"t\"/></HttpSink>"
#define SOURCE "<HttpSource name=\"p\" url=\"http://127.0.0.1:%d/x\" period=\"20ms\"><Output domain=\"dst\" topic=\"t\"/></HttpSource>"

CU_Test (router_http, sink, .fini = test_fini, .timeout = 60)
{
  /* the first is sent again because of an error of the server, the second isn't as it was refused */
  static const int statuses[] = { 503, 200, 400, 0 };
  struct server server;
  server_init (&server, SERVER_RESPONDS, statuses);
  const dds_entity_t app1 = test_create_participant (1);
  dds_router_t *router = start_router (SINK, server.port);
  const dds_entity_t wr = create_endpoint (dds_create_writer, app1, "t");
  write_measurement (wr, 1, 0.5);
  wait_log (&server, "503 {\"sensor\": 1, \"value\": 0.5};200 {\"sensor\": 1, \"value\": 0.5};");
  write_measurement (wr, 2, -3);
  wait_log (&server, "400 {\"sensor\": 2, \"value\": -3};");
  write_measurement (wr, 3, 1e100);
  wait_log (&server, "400 {\"sensor\": 2, \"value\": -3};200 {\"sensor\": 3, \"value\": 1e+100};");
  dds_router_delete (router);
  server_fini (&server);
}

/* The route has the same topic as the sink */
static void sink_unavailable (enum server_mode mode)
{
  struct server server;
  server_init (&server, mode, NULL);
  const dds_entity_t app1 = test_create_participant (1), app2 = test_create_participant (2);
  dds_router_t *router = start_router (SINK, server.port);
  const dds_entity_t wr = create_endpoint (dds_create_writer, app1, "t");
  const dds_entity_t rd = create_endpoint (dds_create_reader, app2, "t");
  test_wait_matched (rd, 1);
  test_wait_matched (wr, 2); /* the route and the sink */
  write_measurement (wr, 0, 0);
  if (mode == SERVER_HANGS)
  {
    const bool requested = test_wait_until (has_request, &server, TEST_TIMEOUT);
    CU_ASSERT_FATAL (requested);
  }
  for (uint32_t i = 1; i < 20; i++)
    write_measurement (wr, i, i);
  const dds_time_t t_end = dds_time () + TEST_TIMEOUT;
  uint32_t n = 0;
  while (n < 20 && dds_time () < t_end)
  {
    Station_Measurement m;
    if (take_measurement (rd, &m))
      n++;
    else
      dds_sleepfor (DDS_MSECS (1));
  }
  CU_ASSERT_EQ_FATAL (n, 20);
  /* the sink also received all of them, although the server is still unavailable */
  const dds_return_t rc = dds_wait_for_acks (wr, TEST_TIMEOUT);
  CU_ASSERT_EQ_FATAL (rc, 0);
  dds_sleepfor (TEST_SETTLE_TIME);
  CU_ASSERT_STREQ_FATAL (server.log, "");
  server_recover (&server);
  /* the first request is repeated, of the others only as many as there is space for in the queue remain */
  wait_log (&server, "{\"sensor\": 19, \"value\": 19};");
  if (mode == SERVER_HANGS)
    CU_ASSERT_STREQ_FATAL (server.log, "200 {\"sensor\": 0, \"value\": 0};200 {\"sensor\": 18, \"value\": 18};200 {\"sensor\": 19, \"value\": 19};");
  dds_router_delete (router);
  server_fini (&server);
}

CU_Test (router_http, sink_hanging_server, .fini = test_fini, .timeout = 60)
{
  sink_unavailable (SERVER_HANGS);
}

CU_Test (router_http, sink_missing_server, .fini = test_fini, .timeout = 60)
{
  sink_unavailable (SERVER_REFUSES);
}

/* Stopping the router doesn't wait for a response */
CU_Test (router_http, stop, .timeout = 60)
{
  struct server server;
  server_init (&server, SERVER_HANGS, NULL);
  dds_router_t *router = start_router (SOURCE, server.port);
  const bool requested = test_wait_until (has_request, &server, TEST_TIMEOUT);
  CU_ASSERT_FATAL (requested);
  const dds_time_t t = dds_time ();
  dds_router_delete (router);
  CU_ASSERT_LT (dds_time () - t, DDS_SECS (5)); /* the timeout for requests is 10s */
  server_fini (&server);
}

CU_Test (router_http, source, .fini = test_fini, .timeout = 60)
{
  static const int statuses[] = { 200, 500, 200, 0 };
  struct server server;
  const dds_entity_t app2 = test_create_participant (2);
  const dds_entity_t rd = dds_create_reader (app2, dds_create_topic (app2, &Station_Measurement_desc, "t", NULL, NULL), NULL, NULL);
  CU_ASSERT_GT_FATAL (rd, 0);
  server_init (&server, SERVER_RESPONDS, statuses);
  dds_router_t *router = start_router (SOURCE, server.port);
  /* the writer isn't transient-local, so the first ones can be missing */
  uint32_t seen = 0;
  double last = 0;
  const dds_time_t t_end = dds_time () + TEST_TIMEOUT;
  while (seen < 20 && dds_time () < t_end)
  {
    Station_Measurement m;
    if (!take_measurement (rd, &m))
      dds_sleepfor (DDS_MSECS (1));
    else if (m.sensor == 2)
    {
      CU_ASSERT_GT_FATAL (m.value, last);
      last = m.value;
      seen++;
    }
    else if (m.sensor == 3)
      CU_ASSERT_FATAL (m.value > -1000.5 && m.value < -999.5);
    else
      CU_ASSERT_EQ_FATAL (m.sensor, 9); /* the response with an error status isn't used */
  }
  CU_ASSERT_EQ_FATAL (seen, 20);
  dds_router_delete (router);
  server_fini (&server);
}

static char messages[4096];

static void collect_messages (void *arg, const dds_log_data_t *data)
{
  (void) arg;
  const size_t len = strlen (messages);
  (void) snprintf (messages + len, sizeof (messages) - len, "%.*s", (int) data->size, data->message);
}

CU_Test (router_http, errors)
{
#define INPUT "<Input domains=\"src\" topic=\"t\"/>"
#define OUTPUT "<Output domain=\"dst\" topic=\"t\"/>"
  static const struct { const char *processor, *error; } tests[] = {
    { "<HttpSink name=\"p\">" INPUT "</HttpSink>", "requires an attribute \"url\"" },
    { "<HttpSink name=\"p\" url=\"file:///x\">" INPUT "</HttpSink>", "requires an attribute \"url\"" },
    { "<HttpSink name=\"p\" url=\"http://x\" queue=\"0\">" INPUT "</HttpSink>", "\"queue\" must be a number" },
    { "<HttpSink name=\"p\" url=\"http://x\" queue=\"5x\">" INPUT "</HttpSink>", "\"queue\" must be a number" },
    { "<HttpSource name=\"p\" url=\"http://x\"/>", "requires an \"Output\"" },
    { "<HttpSource name=\"p\">" OUTPUT "</HttpSource>", "requires an attribute \"url\"" },
    { "<HttpSource name=\"p\" url=\"http://x\" period=\"0s\">" OUTPUT "</HttpSource>", "\"period\" must be greater than 0" }
  };
  for (size_t i = 0; i < sizeof (tests) / sizeof (tests[0]); i++)
  {
    char *config = create_config (tests[i].processor);
    dds_router_t *router = NULL;
    messages[0] = 0;
    dds_set_log_sink (collect_messages, NULL);
    const dds_return_t rc = dds_router_create (&router, 1, (const char * const *) &config);
    dds_set_log_sink (NULL, NULL);
    ddsrt_free (config);
    if (rc == DDS_RETCODE_OK || strstr (messages, tests[i].error) == NULL)
      printf ("expected \"%s\", got \"%s\"\n", tests[i].error, messages);
    CU_ASSERT_LT_FATAL (rc, 0);
    CU_ASSERT_FATAL (strstr (messages, tests[i].error) != NULL);
  }
}
