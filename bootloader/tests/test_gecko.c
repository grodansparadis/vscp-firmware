/*
  Tests of vscp-silabs-gecko-bridge against a simulated Gecko standalone
  UART XMODEM bootloader (Silicon Labs AN1084): menu, XMODEM-CRC upload,
  run.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "gecko_xmodem.h"
#include "protocol_suite.h"
#include "target_adapter.h"
#include "vscp_gecko_boot.h"

#include <stdlib.h>
#include <string.h>

/* ---- The simulated bootloader ------------------------------------ */

typedef enum { G_MENU, G_XMODEM, G_RUNNING } gecko_state_t;

typedef struct {
  gecko_state_t state;
  uint8_t received[16384];
  size_t received_len;
  uint8_t expect_seq;
  char out[512];
  size_t out_len, out_pos;
  uint64_t clock;
  int nak_frames;  /* NAK the next n frames */
  bool nak_first_eot;
  bool eot_naked;
  int cancel_frame; /* CAN at this frame number (1-based), 0: never */
  int frames;
  int duplicates;
  bool entered;
  bool dead; /* no bootloader: nothing answers */
} gecko_sim_t;

static gecko_sim_t sim;

static void
say(const char *s)
{
  size_t n = strlen(s);
  memcpy(sim.out + sim.out_len, s, n);
  sim.out_len += n;
}

static void
say_byte(uint8_t b)
{
  sim.out[sim.out_len++] = (char) b;
}

static void
menu(void)
{
  say("\r\nGecko Bootloader v1.12.0\r\n1. upload gbl\r\n2. run\r\n3. ebl info\r\nBL > ");
}

static bool
sim_write(void *ctx, const uint8_t *d, size_t n, uint32_t timeout)
{
  (void) ctx;
  (void) timeout;
  if (sim.dead) {
    return true;
  }
  if (sim.state == G_MENU) {
    if (n == 1 && d[0] == '\r') {
      menu();
    }
    else if (n == 1 && d[0] == '1') {
      say("\r\nbegin upload\r\n");
      say_byte('C');
      sim.state        = G_XMODEM;
      sim.expect_seq   = 1;
      sim.received_len = 0;
    }
    else if (n == 1 && d[0] == '2') {
      sim.state = G_RUNNING;
    }
    return true;
  }
  if (sim.state != G_XMODEM) {
    return true;
  }
  if (n == 1 && d[0] == 0x04) { /* EOT */
    if (sim.nak_first_eot && !sim.eot_naked) {
      sim.eot_naked = true;
      say_byte(0x15);
      return true;
    }
    say_byte(0x06);
    say("\r\nSerial upload complete\r\n");
    menu();
    sim.state = G_MENU;
    return true;
  }
  if (n != 133 || d[0] != 0x01 || (uint8_t) (d[1] ^ d[2]) != 0xff) {
    say_byte(0x15);
    return true;
  }
  ++sim.frames;
  if (sim.cancel_frame && sim.frames == sim.cancel_frame) {
    say_byte(0x18);
    sim.state = G_MENU;
    return true;
  }
  uint16_t crc = crc_ccitt(0, d + 3, 128); /* XMODEM-CRC starts at 0 */
  if (((d[131] << 8) | d[132]) != crc || sim.nak_frames > 0) {
    if (sim.nak_frames > 0) {
      --sim.nak_frames;
    }
    say_byte(0x15);
    return true;
  }
  if (d[1] == (uint8_t) (sim.expect_seq - 1)) {
    ++sim.duplicates; /* a repeat of a frame we have */
    say_byte(0x06);
    return true;
  }
  if (d[1] != sim.expect_seq) {
    say_byte(0x18);
    return true;
  }
  memcpy(sim.received + sim.received_len, d + 3, 128);
  sim.received_len += 128;
  ++sim.expect_seq;
  say_byte(0x06);
  return true;
}

static bool
sim_read_byte(void *ctx, uint8_t *b, uint32_t timeout)
{
  (void) ctx;
  if (sim.out_pos == sim.out_len) {
    sim.clock += timeout; /* nothing comes: the wait times out */
    return false;
  }
  *b = (uint8_t) sim.out[sim.out_pos++];
  sim.clock += 1;
  if (sim.out_pos == sim.out_len) {
    sim.out_pos = sim.out_len = 0;
  }
  return true;
}

static uint64_t
sim_now(void *ctx)
{
  (void) ctx;
  return sim.clock;
}

static bool
sim_enter(void *ctx)
{
  (void) ctx;
  sim.entered = true;
  sim.state   = G_MENU;
  return true;
}

static const gecko_uart_t uart = { NULL, sim_enter, sim_write, sim_read_byte, sim_now };

static void
sim_reset(void)
{
  memset(&sim, 0, sizeof sim);
  sim.clock = 1;
}

/* The GBL file, padded by XMODEM to 128 bytes with 0xFF */
static bool
received_is(const uint8_t *gbl, size_t size)
{
  if (sim.received_len != (size + 127) / 128 * 128 || memcmp(sim.received, gbl, size) != 0) {
    return false;
  }
  for (size_t i = size; i < sim.received_len; ++i) {
    if (sim.received[i] != 0xff) {
      return false;
    }
  }
  return true;
}

/* ---- The VSCP side ------------------------------------------------ */

TARGET_ADAPTER(vscp_gecko)

#define GBL_SIZE 3000u

static vscp_gecko_boot_t boot;
static uint8_t staging[8192];
static bool activated;

static int
rx_tracking(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  int action = rx(b, ev, page, allow, now);
  activated |= action == VSCP_GECKO_RUN_AFTER_TX;
  return action;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  sim_reset();
  activated = false;
  CHECK(vscp_gecko_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL,
                             mode == CRC_SUM_OF_BLOCKS ? VSCP_GECKO_SUM_OF_BLOCKS : VSCP_GECKO_WHOLE_IMAGE, &uart,
                             staging, GBL_SIZE, sizeof staging));
  t->boot           = &boot;
  t->receive        = rx_tracking;
  t->poll           = poll_fn;
  t->after_activate = VSCP_GECKO_RUN_AFTER_TX;
}

static void
make_gbl(uint8_t *gbl, size_t size)
{
  fill_pattern(gbl, size, 51);
  /* GBL header tag */
  gbl[0] = 0xeb;
  gbl[1] = 0x17;
  gbl[2] = 0xa6;
  gbl[3] = 0x03;
}

static bool
is_committed(const uint8_t *gbl, size_t size)
{
  return activated && received_is(gbl, size);
}

static bool
nothing_committed(void)
{
  return !activated;
}

static void
fail_next(void)
{
  sim.cancel_frame = 3;
}

/* ---------------------------------------------------------------- */

static void
upload_then_run(void)
{
  uint8_t gbl[1000];
  make_gbl(gbl, sizeof gbl);
  sim_reset();
  CHECK(gecko_upload(&uart, gbl, sizeof gbl));
  CHECK(received_is(gbl, sizeof gbl));
  CHECK(sim.state == G_MENU);
  CHECK(gecko_run(&uart));
  CHECK(sim.state == G_RUNNING);
}

static void
naked_frames_are_sent_again(void)
{
  uint8_t gbl[600];
  make_gbl(gbl, sizeof gbl);
  sim_reset();
  sim.nak_frames = 2;
  CHECK(gecko_upload(&uart, gbl, sizeof gbl));
  CHECK(received_is(gbl, sizeof gbl));
  CHECK_EQ(sim.duplicates, 0);
}

static void
too_many_naks_fail(void)
{
  uint8_t gbl[600];
  make_gbl(gbl, sizeof gbl);
  sim_reset();
  sim.nak_frames = 5;
  CHECK(!gecko_upload(&uart, gbl, sizeof gbl));
}

static void
first_eot_nak_is_accepted(void)
{
  uint8_t gbl[300];
  make_gbl(gbl, sizeof gbl);
  sim_reset();
  sim.nak_first_eot = true;
  CHECK(gecko_upload(&uart, gbl, sizeof gbl));
  CHECK(sim.eot_naked);
}

static void
no_bootloader_times_out(void)
{
  uint8_t gbl[300];
  make_gbl(gbl, sizeof gbl);
  sim_reset();
  sim.dead = true; /* the bootloader does not answer */
  CHECK(!gecko_upload(&uart, gbl, sizeof gbl));
}

static void
target_is_untouched_until_activate(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  static uint8_t gbl[GBL_SIZE];
  make_gbl(gbl, sizeof gbl);
  upload_opts_t o = upload_defaults();
  o.send_activate = false;
  CHECK(upload(&t, gbl, sizeof gbl, &o).ok);
  CHECK(!sim.entered);
}

int
main(void)
{
  static const suite_t suite = { "vscp-silabs-gecko-bridge", reset, GBL_SIZE, make_gbl, is_committed,
                                 nothing_committed, fail_next, T_ACTIVATE_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- XMODEM backend\n");
  RUN(upload_then_run);
  RUN(naked_frames_are_sent_again);
  RUN(too_many_naks_fail);
  RUN(first_eot_nak_is_accepted);
  RUN(no_bootloader_times_out);
  RUN(target_is_untouched_until_activate);
  return harness_result("test_gecko");
}
