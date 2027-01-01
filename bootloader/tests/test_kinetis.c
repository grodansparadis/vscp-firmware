/*
  Tests of vscp-nxp-kinetis-bridge against a simulated Kinetis KL27 ROM
  bootloader (NXP MCU bootloader framing over UART).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "kinetis_uart.h"
#include "protocol_suite.h"
#include "target_adapter.h"
#include "vscp_kinetis_boot.h"

#include <stdlib.h>
#include <string.h>

/* ---- The simulated ROM ------------------------------------------- */

#define FLASH_SIZE  (128u * 1024u)
#define SECTOR_SIZE 1024u
#define MAX_PACKET  32u

typedef struct {
  uint8_t flash[FLASH_SIZE];
  bool erased[FLASH_SIZE / SECTOR_SIZE];
  uint8_t out[8192];
  size_t out_len, out_pos;
  /* An open write-memory data phase */
  uint32_t write_addr, write_left;
  uint32_t sector_size;
  int fail_data;      /* NACK-less failure: status error at the end of the n:th write */
  int erases;
  bool entered;
  uint32_t commands;  /* AvailableCommands property */
} kl_sim_t;

static kl_sim_t sim;

static uint16_t
crc16(uint16_t crc, const uint8_t *b, size_t n)
{
  while (n--) {
    crc ^= (uint16_t) (*b++ << 8);
    for (int i = 0; i < 8; ++i) {
      crc = (uint16_t) ((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
  }
  return crc;
}

static uint32_t
le32(const uint8_t *p)
{
  return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

static void
put32(uint8_t *p, uint32_t v)
{
  for (int i = 0; i < 4; ++i) {
    p[i] = (uint8_t) (v >> (8 * i));
  }
}

static void
emit(const uint8_t *d, size_t n)
{
  memcpy(sim.out + sim.out_len, d, n);
  sim.out_len += n;
}

static void
emit_ack(void)
{
  const uint8_t a[2] = { 0x5a, 0xa1 };
  emit(a, 2);
}

static void
emit_packet(uint8_t type, const uint8_t *data, size_t n)
{
  uint8_t h[6] = { 0x5a, type, (uint8_t) n, (uint8_t) (n >> 8) };
  uint16_t crc = crc16(crc16(0, h, 4), data, n);
  h[4]         = (uint8_t) crc;
  h[5]         = (uint8_t) (crc >> 8);
  emit(h, 6);
  emit(data, n);
}

/* A response command packet: tag, flags, 0, 2 params */
static void
emit_response(uint8_t tag, uint8_t flags, uint32_t p0, uint32_t p1)
{
  uint8_t d[12] = { tag, flags, 0, 2 };
  put32(d + 4, p0);
  put32(d + 8, p1);
  emit_packet(0xa4, d, sizeof d);
}

static void
handle_command(const uint8_t *d, size_t n)
{
  const uint8_t tag = d[0];
  const uint32_t a  = n >= 8 ? le32(d + 4) : 0;
  const uint32_t b  = n >= 12 ? le32(d + 8) : 0;
  emit_ack();
  switch (tag) {
    case 7: { /* GetProperty */
      uint32_t v;
      switch (a) {
        case 3: v = 0; break;
        case 4: v = FLASH_SIZE; break;
        case 5: v = sim.sector_size; break;
        case 7: v = sim.commands; break;
        case 0x0b: v = MAX_PACKET; break;
        default: emit_response(0xa7, 0, 10000, 0); return;
      }
      emit_response(0xa7, 0, 0, v);
      return;
    }
    case 2: /* FlashEraseRegion */
      if (a % SECTOR_SIZE || b % SECTOR_SIZE || a + b > FLASH_SIZE) {
        emit_response(0xa0, 0, 105, tag);
        return;
      }
      memset(sim.flash + a, 0xff, b);
      for (uint32_t s = a / SECTOR_SIZE; s < (a + b) / SECTOR_SIZE; ++s) {
        sim.erased[s] = true;
      }
      ++sim.erases;
      emit_response(0xa0, 0, 0, tag);
      return;
    case 4: /* WriteMemory */
      if (a + b > FLASH_SIZE) {
        emit_response(0xa0, 0, 10200, tag);
        return;
      }
      sim.write_addr = a;
      sim.write_left = b;
      emit_response(0xa0, 0, 0, tag);
      return;
    case 3: { /* ReadMemory: response, data packets, then generic response */
      emit_response(0xa3, 1, 0, b);
      for (uint32_t off = 0; off < b; off += MAX_PACKET) {
        uint32_t k = b - off < MAX_PACKET ? b - off : MAX_PACKET;
        emit_packet(0xa5, sim.flash + a + off, k);
      }
      emit_response(0xa0, 0, 0, tag);
      return;
    }
  }
  emit_response(0xa0, 0, 10000, tag);
}

static void
handle_data(const uint8_t *d, size_t n)
{
  emit_ack();
  bool ok = n <= sim.write_left;
  for (size_t i = 0; ok && i < n; ++i) {
    uint32_t at = sim.write_addr + (uint32_t) i;
    ok          = sim.erased[at / SECTOR_SIZE];
    sim.flash[at] &= d[i];
  }
  sim.write_addr += (uint32_t) n;
  sim.write_left -= ok ? (uint32_t) n : 0;
  if (!ok) {
    sim.write_left = 0;
    emit_response(0xa0, 0, 10203, 4);
    return;
  }
  if (sim.write_left == 0) {
    bool fail = sim.fail_data && --sim.fail_data == 0;
    emit_response(0xa0, 0, fail ? 10203 : 0, 4);
  }
}

static bool
sim_write(void *ctx, const uint8_t *d, size_t n, uint32_t timeout)
{
  (void) ctx;
  (void) timeout;
  if (n == 2 && d[0] == 0x5a && d[1] == 0xa1) {
    return true; /* the host acks a packet we sent */
  }
  if (n == 2 && d[0] == 0x5a && d[1] == 0xa6) {
    uint8_t pong[10] = { 0x5a, 0xa7, 0, 2, 1, 'P', 0, 0 };
    uint16_t crc     = crc16(0, pong, 8);
    pong[8]          = (uint8_t) crc;
    pong[9]          = (uint8_t) (crc >> 8);
    emit(pong, 10);
    return true;
  }
  if (n < 6 || d[0] != 0x5a) {
    return false;
  }
  size_t len = d[2] | (size_t) d[3] << 8;
  if (len + 6 != n || (d[4] | d[5] << 8) != crc16(crc16(0, d, 4), d + 6, len)) {
    const uint8_t nak[2] = { 0x5a, 0xa2 };
    emit(nak, 2);
    return true;
  }
  if (d[1] == 0xa4) {
    handle_command(d + 6, len);
  }
  else if (d[1] == 0xa5) {
    handle_data(d + 6, len);
  }
  return true;
}

static bool
sim_read(void *ctx, uint8_t *d, size_t n, uint32_t timeout)
{
  (void) ctx;
  (void) timeout;
  if (sim.out_pos + n > sim.out_len) {
    return false;
  }
  memcpy(d, sim.out + sim.out_pos, n);
  sim.out_pos += n;
  if (sim.out_pos == sim.out_len) {
    sim.out_pos = sim.out_len = 0;
  }
  return true;
}

static bool
sim_enter(void *ctx)
{
  (void) ctx;
  sim.entered = true;
  sim.out_len = sim.out_pos = 0;
  return true;
}

static const kinetis_uart_t uart = { NULL, sim_enter, sim_write, sim_read };

/* A KL27 image: vectors, then the flash configuration field at 0x400 */
static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 17);
  put32(image, 0x20003000);    /* initial stack */
  put32(image + 4, 0x00000411); /* reset handler, Thumb */
  memset(image + 0x400, 0xff, 16);
  image[0x40c] = 0xfe; /* FSEC: not secured */
  image[0x40d] = 0x3f; /* FOPT */
}

static void
sim_reset(void)
{
  uint8_t cfg[4096];
  memset(&sim, 0, sizeof sim);
  sim.sector_size = SECTOR_SIZE;
  sim.commands    = 0x0ffff;
  fill_pattern(sim.flash, sizeof sim.flash, 77);
  /* The part's current flash configuration matches the new image's */
  make_image(cfg, sizeof cfg);
  memcpy(sim.flash + 0x400, cfg + 0x400, 16);
}

/* ---- The VSCP side ------------------------------------------------ */

TARGET_ADAPTER(vscp_kinetis)

#define IMAGE_SIZE 3000u

static vscp_kinetis_boot_t boot;
static uint8_t staging[8192];
static bool activated;

static int
rx_tracking(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  int action = rx(b, ev, page, allow, now);
  activated |= action == VSCP_KINETIS_RESET_AFTER_TX;
  return action;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  sim_reset();
  activated = false;
  CHECK(vscp_kinetis_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL,
                               mode == CRC_SUM_OF_BLOCKS ? VSCP_KINETIS_SUM_OF_BLOCKS : VSCP_KINETIS_WHOLE_IMAGE,
                               &uart, staging, IMAGE_SIZE, sizeof staging));
  t->boot           = &boot;
  t->receive        = rx_tracking;
  t->poll           = poll_fn;
  t->after_activate = VSCP_KINETIS_RESET_AFTER_TX;
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  return activated && memcmp(sim.flash, image, size) == 0;
}

static bool
nothing_committed(void)
{
  return !activated;
}

static void
fail_next(void)
{
  sim.fail_data = 1;
}

/* ---------------------------------------------------------------- */

static void
upload_erases_and_writes_whole_sectors(void)
{
  static uint8_t image[5000];
  make_image(image, sizeof image);
  sim_reset();
  CHECK(kinetis_upload(&uart, image, sizeof image));
  CHECK(memcmp(sim.flash, image, sizeof image) == 0);
  CHECK_EQ(sim.erases, 5);
  CHECK(!sim.erased[5]);
}

static void
target_is_untouched_until_activate(void)
{
  /* The image is staged in RAM; the ROM is entered only on ACTIVATE */
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  static uint8_t image[IMAGE_SIZE];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  o.send_activate = false;
  CHECK(upload(&t, image, sizeof image, &o).ok);
  CHECK(!sim.entered);
}

static void
secured_image_is_refused(void)
{
  static uint8_t image[2048];
  make_image(image, sizeof image);
  image[0x40c] = 0xff; /* would secure the part */
  sim_reset();
  CHECK(!kinetis_upload(&uart, image, sizeof image));
  CHECK(!sim.entered);
}

static void
changed_flash_config_is_refused(void)
{
  static uint8_t image[2048];
  make_image(image, sizeof image);
  image[0x40d] = 0x3b; /* other FOPT than the part has */
  sim_reset();
  CHECK(!kinetis_upload(&uart, image, sizeof image));
  CHECK_EQ(sim.erases, 0);
}

static void
bad_images_are_refused(void)
{
  static uint8_t image[2048];
  make_image(image, sizeof image);
  CHECK(!kinetis_upload(&uart, image, 0x400)); /* no flash config */
  CHECK(!kinetis_upload(&uart, image, 2046));  /* not whole words */
  put32(image + 4, 0x410);                      /* even reset vector */
  CHECK(!kinetis_upload(&uart, image, sizeof image));
  put32(image + 4, 0x10001); /* past the image */
  CHECK(!kinetis_upload(&uart, image, sizeof image));
}

static void
missing_commands_are_refused(void)
{
  static uint8_t image[2048];
  make_image(image, sizeof image);
  sim_reset();
  sim.commands = 0x0ffff & ~(1u << 3); /* no WriteMemory */
  CHECK(!kinetis_upload(&uart, image, sizeof image));
  CHECK_EQ(sim.erases, 0);
}

int
main(void)
{
  static const suite_t suite = { "vscp-nxp-kinetis-bridge", reset, IMAGE_SIZE, make_image, is_committed,
                                 nothing_committed, fail_next, T_ACTIVATE_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- KL27 ROM backend\n");
  RUN(upload_erases_and_writes_whole_sectors);
  RUN(target_is_untouched_until_activate);
  RUN(secured_image_is_refused);
  RUN(changed_flash_config_is_refused);
  RUN(bad_images_are_refused);
  RUN(missing_commands_are_refused);
  return harness_result("test_kinetis");
}
