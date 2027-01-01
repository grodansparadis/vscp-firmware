/*
  Tests of vscp-bootloader-gateways: the staging core, the external tool
  backends (with a fake tool) and the MSP430FR5969 UART BSL backend (with
  a simulated BSL).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#define _POSIX_C_SOURCE 200809L

#include "backends.h"
#include "fake_tool.h"
#include "protocol_suite.h"
#include "target_adapter.h"
#include "vscp_gateway_boot.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

TARGET_ADAPTER(vscp_gateway)

#define IMAGE_SIZE 3000u

static vscp_gateway_boot_t boot;
static uint8_t staging[4096];
static uint8_t programmed[4096];
static size_t programmed_size;
static int programs;
static bool fail_program;

static bool
fake_program(void *ctx, const uint8_t *package, size_t size)
{
  (void) ctx;
  ++programs;
  if (fail_program) {
    fail_program = false;
    return false;
  }
  memcpy(programmed, package, size);
  programmed_size = size;
  return true;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  programs        = 0;
  programmed_size = 0;
  fail_program    = false;
  CHECK(vscp_gateway_boot_init(&boot,
                               NODE_NICKNAME,
                               node_guid,
                               send_fn,
                               NULL,
                               mode == CRC_SUM_OF_BLOCKS ? VSCP_GATEWAY_SUM_OF_BLOCKS : VSCP_GATEWAY_WHOLE_IMAGE,
                               fake_program,
                               NULL,
                               staging,
                               IMAGE_SIZE,
                               sizeof staging));
  t->boot           = &boot;
  t->receive        = rx;
  t->poll           = poll_fn;
  t->after_activate = VSCP_GATEWAY_HANDLED;
}

static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 3);
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  /* Handed over exactly once, with the exact size (no padding) */
  return programs >= 1 && programmed_size == size && memcmp(programmed, image, size) == 0;
}

static bool
nothing_committed(void)
{
  return programmed_size == 0;
}

static void
fail_next(void)
{
  fail_program = true;
}

/* ---------------------------------------------------------------- */

static void
padding_must_be_0xff(void)
{
  /* The bytes past the package in the last block are not part of it; they must be 0xFF */
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[IMAGE_SIZE + 1];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o); /* one byte more than configured */
  CHECK(!r.ok);
  CHECK(reply_last() && reply_last()->type == T_PROGRAM_NACK);
}

static void
init_checks_its_arguments(void)
{
  CHECK(!vscp_gateway_boot_init(&boot, 1, node_guid, send_fn, NULL, VSCP_GATEWAY_SUM_OF_BLOCKS, NULL, NULL, staging,
                                100, sizeof staging));
  CHECK(!vscp_gateway_boot_init(&boot, 1, node_guid, send_fn, NULL, VSCP_GATEWAY_SUM_OF_BLOCKS, fake_program, NULL,
                                staging, sizeof staging + 1, sizeof staging));
  CHECK(!vscp_gateway_boot_init(&boot, 1, node_guid, send_fn, NULL, VSCP_GATEWAY_SUM_OF_BLOCKS, fake_program, NULL,
                                staging, 0, sizeof staging));
}

/* ---- Tool backends, with a fake tool ---------------------------- */

static bool board_entered, board_restarted;

static bool
board_enter(void *b)
{
  (void) b;
  board_entered = true;
  return true;
}

static bool
board_restart(void *b)
{
  (void) b;
  board_restarted = true;
  return true;
}

static void
clear_state(void)
{
  clear_tool_state();
  board_entered = board_restarted = false;
}

static vscp_tool_config_t
tool_config(vscp_tool_target_t target)
{
  vscp_tool_config_t c;
  memset(&c, 0, sizeof c);
  c.target         = target;
  c.executable     = tool_path;
  c.port           = "/dev/ttyUSB-test";
  c.timeout_ms     = 5000;
  c.max_image_size = 1 << 20;
  c.enter          = board_enter;
  c.restart        = board_restart;
  return c;
}

static void
tool_lpc55s69(void)
{
  uint8_t image[1024];
  fill_pattern(image, sizeof image, 11);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_LPC55S69);
  CHECK(vscp_program_with_tool(&c, image, sizeof image));
  CHECK(board_entered && board_restarted);
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "-p /dev/ttyUSB-test flash-erase-region 0 1024\n"));
  CHECK(log && strstr(log, "-p /dev/ttyUSB-test write-memory 0 /"));
  CHECK(log && strstr(log, "read-memory 0 1024 /"));
  free(log);
  char *fw = read_tool_file("firmware", &n);
  CHECK(fw && n == sizeof image && memcmp(fw, image, n) == 0);
  free(fw);

  /* LPC55: whole 512-byte pages only */
  CHECK(!vscp_program_with_tool(&c, image, 1000));
}

static void
tool_readback_mismatch_fails(void)
{
  uint8_t image[512];
  fill_pattern(image, sizeof image, 12);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_LPC55S69);
  /* The read-memory step fails: no readback, so the compare fails */
  setenv("FAKE_TOOL_FAIL", "read-memory", 1);
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  CHECK(!board_restarted);
}

static void
tool_arduino_due(void)
{
  uint8_t image[700];
  fill_pattern(image, sizeof image, 13);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_ARDUINO_DUE);
  c.restart            = NULL; /* bossac -R resets the board */
  CHECK(vscp_program_with_tool(&c, image, sizeof image));
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "--port=/dev/ttyUSB-test -U false -e -w -v -b /"));
  CHECK(log && strstr(log, "/firmware.bin -R\n"));
  free(log);
}

/* Parses Intel HEX into out (filled with 0xFF); returns the highest address + 1, 0 on error */
static size_t
parse_hex(const char *text, uint8_t *out, size_t cap)
{
  size_t top     = 0;
  uint32_t upper = 0;
  bool end       = false;
  memset(out, 0xff, cap);
  while (*text && !end) {
    unsigned count, addr, type, sum = 0, b;
    if (*text != ':' || sscanf(text + 1, "%2x%4x%2x", &count, &addr, &type) != 3) {
      return 0;
    }
    sum = count + (addr >> 8) + (addr & 255) + type;
    const char *p = text + 9;
    uint8_t data[256];
    for (unsigned i = 0; i <= count; ++i, p += 2) {
      if (sscanf(p, "%2x", &b) != 1) {
        return 0;
      }
      if (i < count) {
        data[i] = (uint8_t) b;
      }
      sum += b;
    }
    if (sum & 255) {
      return 0; /* bad checksum */
    }
    if (type == 0) {
      size_t a = upper + addr;
      if (a + count > cap) {
        return 0;
      }
      memcpy(out + a, data, count);
      top = a + count > top ? a + count : top;
    }
    else if (type == 4) {
      upper = (uint32_t) ((data[0] << 8) | data[1]) << 16;
    }
    else if (type == 1) {
      end = true;
    }
    while (*p == '\r' || *p == '\n') {
      ++p;
    }
    text = p;
  }
  return end ? top : 0;
}

static void
tool_renesas_ra_writes_intel_hex(void)
{
  /* Larger than 64 KiB, so the HEX needs extended address records */
  const size_t size = 70000;
  uint8_t *image    = (uint8_t *) malloc(size);
  uint8_t *parsed   = (uint8_t *) malloc(size + 1024);
  fill_pattern(image, size, 14);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_RENESAS_RA_UART);
  CHECK(vscp_program_with_tool(&c, image, size));
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "-d RA -port /dev/ttyUSB-test -if uart -file /"));
  CHECK(log && strstr(log, "/firmware.hex -a\n"));
  free(log);
  char *hex = read_tool_file("firmware", &n);
  CHECK(hex && strstr(hex, ":020000040001F9"));
  CHECK(hex && parse_hex(hex, parsed, size + 1024) == size);
  CHECK(memcmp(parsed, image, size) == 0);
  free(hex);
  free(image);
  free(parsed);
}

static void
tool_ch32v307(void)
{
  uint8_t image[2048];
  fill_pattern(image, sizeof image, 15);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_CH32V307);
  CHECK(vscp_program_with_tool(&c, image, sizeof image));
  size_t n;
  char *log = read_tool_file("log", &n);
  CHECK(log && strstr(log, "--serial --port /dev/ttyUSB-test info --chip CH32V307\n"));
  CHECK(log && strstr(log, "--serial --port /dev/ttyUSB-test flash --no-reset /"));
  free(log);

  /* The chip check fails: nothing is flashed */
  clear_state();
  setenv("FAKE_TOOL_FAIL", "info --chip", 1);
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  log = read_tool_file("log", &n);
  CHECK(log && !strstr(log, " flash "));
  free(log);
}

static void
tool_timeout_kills_the_tool(void)
{
  uint8_t image[512];
  fill_pattern(image, sizeof image, 16);
  clear_state();
  vscp_tool_config_t c = tool_config(VSCP_ARDUINO_DUE);
  c.timeout_ms         = 300;
  setenv("FAKE_TOOL_SLEEP", "10", 1);
  struct timespec a, b;
  clock_gettime(CLOCK_MONOTONIC, &a);
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  clock_gettime(CLOCK_MONOTONIC, &b);
  double s = (double) (b.tv_sec - a.tv_sec) + (double) (b.tv_nsec - a.tv_nsec) / 1e9;
  CHECK(s < 3.0);
}

static void
tool_config_is_checked(void)
{
  uint8_t image[512] = { 0 };
  vscp_tool_config_t c = tool_config(VSCP_CH32V307);
  c.executable         = "tool"; /* not absolute */
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  c      = tool_config(VSCP_CH32V307);
  c.port = "ttyUSB0"; /* not a device */
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  c                = tool_config(VSCP_CH32V307);
  c.max_image_size = 100;
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
  c         = tool_config(VSCP_CH32V307);
  c.restart = NULL;
  CHECK(!vscp_program_with_tool(&c, image, sizeof image));
}

/* ---- MSP430FR5969 BSL, simulated --------------------------------- */

#define MSP_BASE  0x4400u
#define MSP_LIMIT 0x14000u

typedef struct {
  uint8_t mem[MSP_LIMIT];
  uint8_t password[32];
  bool unlocked;
  uint8_t out[128];
  size_t out_len, out_pos;
  uint32_t last_write; /* address of the last write command */
  uint32_t writes_after_reset_vector;
  bool reset_vector_written;
  bool signature_written;
  bool entered, restarted;
  int corrupt_reads; /* flip a byte in the next read reply */
} bsl_t;

static bsl_t bsl;

static uint16_t
bsl_crc(const uint8_t *d, size_t n)
{
  return crc_ccitt(0xffff, d, n);
}

static void
bsl_reply(const uint8_t *core, size_t n)
{
  uint16_t crc = bsl_crc(core, n);
  bsl.out[0]   = 0x00; /* ACK of the frame */
  bsl.out[1]   = 0x80;
  bsl.out[2]   = (uint8_t) n;
  bsl.out[3]   = 0;
  memcpy(bsl.out + 4, core, n);
  bsl.out[4 + n] = (uint8_t) crc;
  bsl.out[5 + n] = (uint8_t) (crc >> 8);
  bsl.out_len    = n + 6;
  bsl.out_pos    = 0;
}

static bool
bsl_write(void *b, const uint8_t *frame, size_t size, uint32_t timeout)
{
  (void) b;
  (void) timeout;
  const uint8_t ok[2]     = { 0x3b, 0x00 };
  const uint8_t locked[2] = { 0x3b, 0x04 };
  if (size < 5 || frame[0] != 0x80) {
    return false;
  }
  size_t n = frame[1] | (size_t) frame[2] << 8;
  if (n + 5 != size || bsl_crc(frame + 3, n) != (frame[3 + n] | frame[4 + n] << 8)) {
    return false;
  }
  const uint8_t *c = frame + 3;
  uint32_t addr    = n >= 4 ? (uint32_t) (c[1] | c[2] << 8 | c[3] << 16) : 0;
  switch (c[0]) {
    case 0x11:
      bsl.unlocked = n == 33 && memcmp(c + 1, bsl.password, 32) == 0;
      bsl_reply(bsl.unlocked ? ok : locked, 2);
      return true;
    case 0x10: {
      if (!bsl.unlocked) {
        bsl_reply(locked, 2);
        return true;
      }
      size_t count = n - 4;
      if (addr + count > MSP_LIMIT) {
        return false;
      }
      if (bsl.reset_vector_written) {
        ++bsl.writes_after_reset_vector;
      }
      if (addr <= 0xfffe && addr + count > 0xfffe) {
        bsl.reset_vector_written = true;
      }
      if (addr < 0xff90 && addr + count > 0xff80) {
        bsl.signature_written = true;
      }
      memcpy(bsl.mem + addr, c + 4, count);
      bsl.last_write = addr;
      bsl_reply(ok, 2);
      return true;
    }
    case 0x18: {
      uint8_t r[65];
      size_t count = c[4] | (size_t) c[5] << 8;
      if (!bsl.unlocked || count > 64 || addr + count > MSP_LIMIT) {
        return false;
      }
      r[0] = 0x3a;
      memcpy(r + 1, bsl.mem + addr, count);
      if (bsl.corrupt_reads && --bsl.corrupt_reads == 0) {
        r[1] ^= 0x40;
      }
      bsl_reply(r, count + 1);
      return true;
    }
  }
  return false;
}

static bool
bsl_read(void *b, uint8_t *data, size_t size, uint32_t timeout)
{
  (void) b;
  (void) timeout;
  if (bsl.out_pos + size > bsl.out_len) {
    return false;
  }
  memcpy(data, bsl.out + bsl.out_pos, size);
  bsl.out_pos += size;
  return true;
}

static bool
bsl_enter(void *b)
{
  (void) b;
  bsl.entered = true;
  return true;
}

static bool
bsl_restart(void *b)
{
  (void) b;
  bsl.restarted = true;
  return true;
}

static vscp_msp430_config_t
msp_config(void)
{
  vscp_msp430_config_t c;
  memset(&c, 0, sizeof c);
  c.enter   = bsl_enter;
  c.restart = bsl_restart;
  c.write   = bsl_write;
  c.read    = bsl_read;
  for (int i = 0; i < 32; ++i) {
    c.password[i] = (uint8_t) (0xa0 + i);
  }
  return c;
}

static uint8_t msp_image[MSP_LIMIT - MSP_BASE];

static void
msp_reset(void)
{
  memset(&bsl, 0, sizeof bsl);
  memset(bsl.mem, 0xff, sizeof bsl.mem);
  for (int i = 0; i < 32; ++i) {
    bsl.password[i] = (uint8_t) (0xa0 + i);
  }
  fill_pattern(msp_image, sizeof msp_image, 21);
  memset(msp_image + (0xff80 - MSP_BASE), 0xff, 16); /* signatures: left alone */
  msp_image[0xfffe - MSP_BASE] = 0x00;                 /* reset vector 0x4400 */
  msp_image[0xffff - MSP_BASE] = 0x44;
}

static void
msp430_programs_the_whole_image(void)
{
  msp_reset();
  vscp_msp430_config_t c = msp_config();
  CHECK(vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image));
  CHECK(bsl.entered && bsl.restarted);
  CHECK(memcmp(bsl.mem + MSP_BASE, msp_image, 0xff80 - MSP_BASE) == 0);
  CHECK(memcmp(bsl.mem + 0xff90, msp_image + (0xff90 - MSP_BASE), MSP_LIMIT - 0xff90) == 0);
  CHECK(!bsl.signature_written);
  /* The reset vector is written last, so a broken transfer leaves no half image that starts */
  CHECK(bsl.reset_vector_written);
  CHECK_EQ(bsl.writes_after_reset_vector, 0);
}

static void
msp430_refuses_bad_images(void)
{
  vscp_msp430_config_t c = msp_config();
  msp_reset();
  CHECK(!vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image - 1)); /* wrong size */
  msp_image[0xff85 - MSP_BASE] = 0x12;                                    /* a signature byte set */
  CHECK(!vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image));
  msp_reset();
  msp_image[0xfffe - MSP_BASE] = 0x01; /* odd reset vector */
  CHECK(!vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image));
  CHECK(!bsl.entered);
}

static void
msp430_wrong_password_fails(void)
{
  msp_reset();
  vscp_msp430_config_t c = msp_config();
  c.password[5] ^= 1;
  CHECK(!vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image));
  CHECK(!bsl.restarted);
}

static void
msp430_verify_error_stops(void)
{
  msp_reset();
  vscp_msp430_config_t c = msp_config();
  bsl.corrupt_reads      = 3;
  CHECK(!vscp_program_msp430fr5969(&c, msp_image, sizeof msp_image));
  CHECK(!bsl.reset_vector_written);
  CHECK(!bsl.restarted);
}

int
main(void)
{
  static const suite_t suite = { "vscp-bootloader-gateways", reset, IMAGE_SIZE, make_image, is_committed,
                                 nothing_committed, fail_next, T_ACTIVATE_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- vscp-bootloader-gateways specific\n");
  RUN(padding_must_be_0xff);
  RUN(init_checks_its_arguments);

  make_fake_tool();
  RUN(tool_lpc55s69);
  RUN(tool_readback_mismatch_fails);
  RUN(tool_arduino_due);
  RUN(tool_renesas_ra_writes_intel_hex);
  RUN(tool_ch32v307);
  RUN(tool_timeout_kills_the_tool);
  RUN(tool_config_is_checked);
  remove_fake_tool();

  RUN(msp430_programs_the_whole_image);
  RUN(msp430_refuses_bad_images);
  RUN(msp430_wrong_password_fails);
  RUN(msp430_verify_error_stops);
  return harness_result("test_gateways");
}
