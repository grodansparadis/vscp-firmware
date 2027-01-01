/*
  Tests of vscp-raspberry-pi-pico-bridge: the staging core and the
  picotool backend (with a fake picotool), including the UF2 checks.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#define _POSIX_C_SOURCE 200809L

#include "fake_tool.h"
#include "picotool_posix.h"
#include "protocol_suite.h"
#include "target_adapter.h"
#include "vscp_pico_boot.h"

#include <stdlib.h>
#include <string.h>

TARGET_ADAPTER(vscp_pico)

#define UF2_BLOCKS 6u
#define UF2_SIZE   (UF2_BLOCKS * 512u)

#define FAMILY_RP2040     0xe48bff56u
#define FAMILY_RP2350_ARM 0xe48bff59u

static vscp_pico_boot_t boot;
static uint8_t staging[4096];
static uint8_t delivered[4096];
static size_t delivered_size;
static bool fail_update;

static bool
fake_update(void *ctx, const uint8_t *uf2, size_t size)
{
  (void) ctx;
  if (fail_update) {
    fail_update = false;
    return false;
  }
  memcpy(delivered, uf2, size);
  delivered_size = size;
  return true;
}

static void
put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t) v;
  p[1] = (uint8_t) (v >> 8);
  p[2] = (uint8_t) (v >> 16);
  p[3] = (uint8_t) (v >> 24);
}

/* A UF2 file: 256 payload bytes per block, flash at 0x10000000 */
static void
make_uf2_family(uint8_t *uf2, size_t size, uint32_t family)
{
  const uint32_t blocks = (uint32_t) (size / 512);
  memset(uf2, 0, size);
  for (uint32_t i = 0; i < blocks; ++i) {
    uint8_t *b = uf2 + i * 512;
    put32(b, 0x0a324655);
    put32(b + 4, 0x9e5d5157);
    put32(b + 8, 0x00002000); /* family id present */
    put32(b + 12, 0x10000000 + i * 256);
    put32(b + 16, 256);
    put32(b + 20, i);
    put32(b + 24, blocks);
    put32(b + 28, family);
    fill_pattern(b + 32, 256, i + 40);
    put32(b + 508, 0x0ab16f30);
  }
}

static void
make_uf2(uint8_t *uf2, size_t size)
{
  make_uf2_family(uf2, size, FAMILY_RP2040);
}

static void
reset(crc_mode_t mode, target_t *t)
{
  delivered_size = 0;
  fail_update    = false;
  CHECK(vscp_pico_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL,
                            mode == CRC_SUM_OF_BLOCKS ? VSCP_PICO_SUM_OF_BLOCKS : VSCP_PICO_WHOLE_IMAGE, fake_update,
                            NULL, staging, UF2_SIZE, sizeof staging));
  t->boot           = &boot;
  t->receive        = rx;
  t->poll           = poll_fn;
  t->after_activate = VSCP_PICO_HANDLED;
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
  fail_update = true;
}

static void
uf2_size_must_be_whole_uf2_blocks(void)
{
  CHECK(!vscp_pico_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL, VSCP_PICO_SUM_OF_BLOCKS, fake_update,
                             NULL, staging, UF2_SIZE - 256, sizeof staging));
}

/* ---- picotool backend ------------------------------------------- */

static unsigned bus_no = 3, address_no = 9;
static bool entered;

static bool
enter_bootsel(void *ctx, unsigned *bus, unsigned *address)
{
  (void) ctx;
  entered  = true;
  *bus     = bus_no;
  *address = address_no;
  return true;
}

static vscp_picotool_config_t
config(vscp_pico_chip_t chip)
{
  vscp_picotool_config_t c = { tool_path, chip, 5000, NULL, enter_bootsel };
  return c;
}

static void
picotool_loads_and_verifies(void)
{
  uint8_t uf2[UF2_SIZE];
  make_uf2(uf2, sizeof uf2);
  clear_tool_state();
  vscp_picotool_config_t c = config(VSCP_PICO_RP2040);
  CHECK(vscp_picotool_load(&c, uf2, sizeof uf2));
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "load --verify --execute /tmp/vscp-pico-"));
  CHECK(log && strstr(log, "/update.uf2 --bus 3 --address 9 --vid 11914 --pid 3\n"));
  free(log);
  char *copy = read_tool_file("firmware", &n);
  CHECK(copy && n == sizeof uf2 && memcmp(copy, uf2, n) == 0);
  free(copy);

  /* RP2350 uses USB PID 15 */
  make_uf2_family(uf2, sizeof uf2, FAMILY_RP2350_ARM);
  clear_tool_state();
  c = config(VSCP_PICO_RP2350);
  CHECK(vscp_picotool_load(&c, uf2, sizeof uf2));
  log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "--pid 15\n"));
  free(log);
}

static void
picotool_checks_the_uf2(void)
{
  uint8_t uf2[UF2_SIZE];
  vscp_picotool_config_t c = config(VSCP_PICO_RP2040);
  entered                  = false;

  make_uf2_family(uf2, sizeof uf2, FAMILY_RP2350_ARM); /* wrong chip */
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  make_uf2(uf2, sizeof uf2);
  uf2[512 * 2 + 508] ^= 1; /* bad end magic in block 2 */
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  make_uf2(uf2, sizeof uf2);
  put32(uf2 + 16, 477); /* payload too large */
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  make_uf2_family(uf2, sizeof uf2, 0x12345678); /* no Pico family at all */
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  make_uf2(uf2, sizeof uf2);
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2 - 1));
  CHECK(!entered);
}

static void
picotool_checks_the_usb_address(void)
{
  uint8_t uf2[UF2_SIZE];
  make_uf2(uf2, sizeof uf2);
  vscp_picotool_config_t c = config(VSCP_PICO_RP2040);
  clear_tool_state();
  bus_no = 0;
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  bus_no     = 3;
  address_no = 128;
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  address_no = 9;
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log == NULL); /* picotool was never run */
  free(log);
}

static void
picotool_failure_and_timeout(void)
{
  uint8_t uf2[UF2_SIZE];
  make_uf2(uf2, sizeof uf2);
  vscp_picotool_config_t c = config(VSCP_PICO_RP2040);
  clear_tool_state();
  setenv("FAKE_TOOL_FAIL", "load", 1);
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  clear_tool_state();
  setenv("FAKE_TOOL_SLEEP", "10", 1);
  c.timeout_ms = 300;
  CHECK(!vscp_picotool_load(&c, uf2, sizeof uf2));
  clear_tool_state();
}

int
main(void)
{
  static const suite_t suite = { "vscp-raspberry-pi-pico-bridge", reset, UF2_SIZE, make_uf2, is_committed,
                                 nothing_committed, fail_next, T_ACTIVATE_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- pico specific\n");
  RUN(uf2_size_must_be_whole_uf2_blocks);
  make_fake_tool();
  RUN(picotool_loads_and_verifies);
  RUN(picotool_checks_the_uf2);
  RUN(picotool_checks_the_usb_address);
  RUN(picotool_failure_and_timeout);
  remove_fake_tool();
  return harness_result("test_pico");
}
