/*
  Tests of vscp-nordic-nrf52-bridge: the staging core and the nrfutil
  serial DFU backend (with a fake nrfutil).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#define _POSIX_C_SOURCE 200809L

#include "fake_tool.h"
#include "nrfutil_posix.h"
#include "protocol_suite.h"
#include "target_adapter.h"
#include "vscp_nordic_boot.h"

#include <stdlib.h>
#include <string.h>

TARGET_ADAPTER(vscp_nordic)

#define PACKAGE_SIZE 2500u

static vscp_nordic_boot_t boot;
static uint8_t staging[4096];
static uint8_t delivered[4096];
static size_t delivered_size;
static bool fail_dfu;

static bool
fake_dfu(void *ctx, const uint8_t *package, size_t size)
{
  (void) ctx;
  if (fail_dfu) {
    fail_dfu = false;
    return false;
  }
  memcpy(delivered, package, size);
  delivered_size = size;
  return true;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  delivered_size = 0;
  fail_dfu       = false;
  CHECK(vscp_nordic_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL,
                              mode == CRC_SUM_OF_BLOCKS ? VSCP_NORDIC_SUM_OF_BLOCKS : VSCP_NORDIC_WHOLE_IMAGE,
                              fake_dfu, NULL, staging, PACKAGE_SIZE, sizeof staging));
  t->boot           = &boot;
  t->receive        = rx;
  t->poll           = poll_fn;
  t->after_activate = VSCP_NORDIC_HANDLED;
}

static void
make_zip(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 31);
  memcpy(image, "PK\x03\x04", 4);
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  return delivered_size == size && memcmp(delivered, image, size) == 0;
}

static bool
nothing_committed(void)
{
  return delivered_size == 0;
}

static void
fail_next(void)
{
  fail_dfu = true;
}

/* ---- nrfutil backend -------------------------------------------- */

static bool entered;

static bool
enter_dfu(void *ctx)
{
  (void) ctx;
  entered = true;
  return true;
}

static vscp_nrfutil_config_t
config(void)
{
  vscp_nrfutil_config_t c = { tool_path, "/dev/ttyACM7", 115200, 5000, NULL, enter_dfu };
  return c;
}

static void
nrfutil_runs_serial_dfu(void)
{
  uint8_t zip[PACKAGE_SIZE];
  make_zip(zip, sizeof zip);
  clear_tool_state();
  entered                 = false;
  vscp_nrfutil_config_t c = config();
  CHECK(vscp_nrfutil_serial_dfu(&c, zip, sizeof zip));
  CHECK(entered);
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "nrf5sdk-tools dfu serial --package /tmp/vscp-nrf52-dfu-"));
  CHECK(log && strstr(log, "/update.zip --port /dev/ttyACM7 --baud-rate 115200\n"));
  free(log);
  char *copy = read_tool_file("firmware", &n);
  CHECK(copy && n == sizeof zip && memcmp(copy, zip, n) == 0);
  free(copy);
}

static void
nrfutil_refuses_what_is_not_a_zip(void)
{
  uint8_t data[100];
  fill_pattern(data, sizeof data, 1);
  clear_tool_state();
  entered                 = false;
  vscp_nrfutil_config_t c = config();
  CHECK(!vscp_nrfutil_serial_dfu(&c, data, sizeof data));
  CHECK(!entered);
  c.executable = "nrfutil"; /* not absolute */
  make_zip(data, sizeof data);
  CHECK(!vscp_nrfutil_serial_dfu(&c, data, sizeof data));
}

static void
nrfutil_failure_and_timeout(void)
{
  uint8_t zip[200];
  make_zip(zip, sizeof zip);
  vscp_nrfutil_config_t c = config();
  clear_tool_state();
  setenv("FAKE_TOOL_FAIL", "dfu serial", 1);
  CHECK(!vscp_nrfutil_serial_dfu(&c, zip, sizeof zip));
  clear_tool_state();
  setenv("FAKE_TOOL_SLEEP", "10", 1);
  c.timeout_ms = 300;
  CHECK(!vscp_nrfutil_serial_dfu(&c, zip, sizeof zip));
  clear_tool_state();
}

int
main(void)
{
  static const suite_t suite = { "vscp-nordic-nrf52-bridge", reset, PACKAGE_SIZE, make_zip, is_committed,
                                 nothing_committed, fail_next, T_ACTIVATE_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- nrfutil backend\n");
  make_fake_tool();
  RUN(nrfutil_runs_serial_dfu);
  RUN(nrfutil_refuses_what_is_not_a_zip);
  RUN(nrfutil_failure_and_timeout);
  remove_fake_tool();
  return harness_result("test_nordic");
}
