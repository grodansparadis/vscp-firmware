/*
  Tests of vscp-stm32-rom-bridge against a simulated STM32 system memory
  loader (ST AN3155 USART protocol).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "profiles.h"
#include "protocol_suite.h"
#include "stm32_rom.h"
#include "target_adapter.h"
#include "vscp_stm32_boot.h"

#include <stdlib.h>
#include <string.h>

/* ---- The simulated ROM loader ------------------------------------ */

#define ACK  0x79
#define NACK 0x1f

typedef enum { S_SYNC, S_CMD, S_WRITE_ADDR, S_WRITE_DATA, S_READ_ADDR, S_READ_LEN, S_ERASE } rom_state_t;

typedef struct {
  const stm32_rom_profile_t *profile;
  uint8_t flash[512 * 1024];
  bool erased[64];
  int erase_count;
  rom_state_t state;
  uint8_t erase_cmd;
  uint32_t address;
  uint8_t out[300];
  size_t out_len, out_pos;
  uint16_t pid;           /* reported product id */
  bool legacy_erase;      /* offer 0x43 instead of 0x44 */
  bool no_read;           /* leave Read Memory out of GET */
  int fail_writes;        /* NACK the n:th write data from now */
  int corrupt_reads;      /* flip a bit in the n:th read from now */
  bool synced;
  int enters;
} rom_sim_t;

static rom_sim_t sim;

static void
out(const uint8_t *d, size_t n)
{
  memcpy(sim.out + sim.out_len, d, n);
  sim.out_len += n;
}

static void
out1(uint8_t b)
{
  out(&b, 1);
}

static uint8_t
xor_of(const uint8_t *d, size_t n)
{
  uint8_t x = 0;
  for (size_t i = 0; i < n; ++i) {
    x ^= d[i];
  }
  return x;
}

static int
unit_of(uint32_t offset)
{
  uint32_t at = 0;
  for (size_t i = 0; i < sim.profile->count; ++i) {
    if (offset < at + sim.profile->units[i].size) {
      return (int) i;
    }
    at += sim.profile->units[i].size;
  }
  return -1;
}

static bool
erase_unit(uint16_t id)
{
  uint32_t at = 0;
  for (size_t i = 0; i < sim.profile->count; ++i) {
    if (sim.profile->units[i].id == id) {
      memset(sim.flash + at, 0xff, sim.profile->units[i].size);
      sim.erased[i] = true;
      ++sim.erase_count;
      return true;
    }
    at += sim.profile->units[i].size;
  }
  return false;
}

static bool
sim_write(void *ctx, const uint8_t *d, size_t n, uint32_t timeout)
{
  (void) ctx;
  (void) timeout;
  /* Discard any reply bytes nobody read */
  sim.out_len = sim.out_pos = 0;

  switch (sim.state) {
    case S_SYNC:
      if (n == 1 && d[0] == 0x7f) {
        sim.synced = true;
        sim.state  = S_CMD;
        out1(ACK);
        return true;
      }
      return false;

    case S_CMD:
      if (n != 2 || (uint8_t) (d[0] ^ d[1]) != 0xff) {
        out1(NACK);
        return true;
      }
      out1(ACK);
      switch (d[0]) {
        case 0x00: { /* GET */
          uint8_t cmds[16];
          size_t k  = 0;
          cmds[k++] = 0x31; /* bootloader version 3.1 */
          cmds[k++] = 0x00;
          cmds[k++] = 0x01;
          cmds[k++] = 0x02;
          if (!sim.no_read) {
            cmds[k++] = 0x11;
          }
          cmds[k++] = 0x21;
          cmds[k++] = 0x31;
          cmds[k++] = sim.legacy_erase ? 0x43 : 0x44;
          cmds[k++] = 0x63;
          out1((uint8_t) (k - 1));
          out(cmds, k);
          out1(ACK);
          break;
        }
        case 0x02: { /* GET ID */
          uint8_t r[4] = { 1, (uint8_t) (sim.pid >> 8), (uint8_t) sim.pid, ACK };
          out(r, 4);
          break;
        }
        case 0x31:
          sim.state = S_WRITE_ADDR;
          break;
        case 0x11:
          sim.state = S_READ_ADDR;
          break;
        case 0x43:
        case 0x44:
          sim.erase_cmd = d[0];
          sim.state     = S_ERASE;
          break;
        default:
          sim.out_len = 0;
          out1(NACK);
      }
      return true;

    case S_WRITE_ADDR:
    case S_READ_ADDR:
      if (n != 5 || xor_of(d, 4) != d[4]) {
        sim.state = S_CMD;
        out1(NACK);
        return true;
      }
      sim.address = (uint32_t) d[0] << 24 | (uint32_t) d[1] << 16 | (uint32_t) d[2] << 8 | d[3];
      sim.state   = sim.state == S_WRITE_ADDR ? S_WRITE_DATA : S_READ_LEN;
      out1(ACK);
      return true;

    case S_WRITE_DATA: {
      sim.state    = S_CMD;
      size_t count = (size_t) d[0] + 1;
      uint32_t off = sim.address - sim.profile->base;
      if (n != count + 2 || xor_of(d, count + 1) != d[count + 1] || (sim.fail_writes && --sim.fail_writes == 0)) {
        out1(NACK);
        return true;
      }
      int u = unit_of(off);
      if (u < 0 || !sim.erased[u]) {
        out1(NACK); /* writing flash that was not erased in this session */
        return true;
      }
      for (size_t i = 0; i < count; ++i) {
        sim.flash[off + i] &= d[1 + i]; /* flash can only clear bits */
      }
      out1(ACK);
      return true;
    }

    case S_READ_LEN: {
      sim.state = S_CMD;
      if (n != 2 || (uint8_t) (d[0] ^ d[1]) != 0xff) {
        out1(NACK);
        return true;
      }
      out1(ACK);
      size_t count = (size_t) d[0] + 1;
      uint8_t r[256];
      memcpy(r, sim.flash + (sim.address - sim.profile->base), count);
      if (sim.corrupt_reads && --sim.corrupt_reads == 0) {
        r[10] ^= 1;
      }
      out(r, count);
      return true;
    }

    case S_ERASE:
      sim.state = S_CMD;
      if (sim.erase_cmd == 0x44) {
        if (n != 5 || d[0] || d[1] || xor_of(d, 4) != d[4]) {
          out1(NACK);
          return true;
        }
        out1(erase_unit((uint16_t) (d[2] << 8 | d[3])) ? ACK : NACK);
      }
      else {
        if (n != 3 || d[0] || xor_of(d, 2) != d[2]) {
          out1(NACK);
          return true;
        }
        out1(erase_unit(d[1]) ? ACK : NACK);
      }
      return true;
  }
  return false;
}

static bool
sim_read(void *ctx, uint8_t *d, size_t n, uint32_t timeout)
{
  (void) ctx;
  (void) timeout;
  if (sim.out_pos + n > sim.out_len) {
    return false; /* timeout */
  }
  memcpy(d, sim.out + sim.out_pos, n);
  sim.out_pos += n;
  return true;
}

static bool
sim_enter(void *ctx)
{
  (void) ctx;
  ++sim.enters;
  sim.state  = S_SYNC;
  sim.synced = false;
  memset(sim.erased, 0, sizeof sim.erased);
  return true;
}

static void
sim_reset(const stm32_rom_profile_t *profile)
{
  memset(&sim, 0, sizeof sim);
  sim.profile = profile;
  sim.pid     = profile->product_id;
  /* Old contents: not 0xFF, so a missing erase shows */
  fill_pattern(sim.flash, sizeof sim.flash, 99);
}

static const stm32_rom_io_t io = { NULL, sim_enter, sim_write, sim_read };

/* ---- The VSCP side ------------------------------------------------ */

TARGET_ADAPTER(vscp_stm32)

static vscp_stm32_boot_t boot;
static stm32_rom_t rom;
static bool activated;

static int
rx_tracking(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  int action = rx(b, ev, page, allow, now);
  if (action == VSCP_STM32_REBOOT_AFTER_TX) {
    activated = true;
  }
  return action;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  sim_reset(&stm32_rom_f103c8);
  activated = false;
  CHECK(stm32_rom_init(&rom, &io, &stm32_rom_f103c8));
  vscp_stm32_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL,
                       mode == CRC_SUM_OF_BLOCKS ? VSCP_STM32_SUM_OF_BLOCKS : VSCP_STM32_WHOLE_IMAGE, &rom);
  t->boot           = &boot;
  t->receive        = rx_tracking;
  t->poll           = poll_fn;
  t->after_activate = VSCP_STM32_REBOOT_AFTER_TX;
}

static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 5);
}

static bool
flash_holds(const uint8_t *image, size_t size)
{
  size_t padded = (size + 255) / 256 * 256;
  for (size_t i = size; i < padded; ++i) {
    if (sim.flash[i] != 0xff) {
      return false;
    }
  }
  return memcmp(sim.flash, image, size) == 0;
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  return activated && flash_holds(image, size);
}

static bool
nothing_committed(void)
{
  return !activated;
}

static void
fail_next(void)
{
  sim.fail_writes = 2;
}

/* ---------------------------------------------------------------- */

static void
erases_only_the_pages_it_writes(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[3000]; /* 12 blocks: 3 pages of 1 KiB */
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK_EQ(r.block_count, 256); /* 64 KiB */
  CHECK_EQ(sim.erase_count, 3);
  CHECK(sim.erased[0] && sim.erased[1] && sim.erased[2] && !sim.erased[3]);
  CHECK(flash_holds(image, sizeof image));
  CHECK_EQ(sim.enters, 1);
}

static void
legacy_erase_command(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  sim.legacy_erase = true;
  uint8_t image[1500];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK_EQ(sim.erase_count, 2);
  CHECK(flash_holds(image, sizeof image));
}

static void
sectors_of_different_size(void)
{
  /* STM32F401RE: 16 KiB sectors first, then 64 and 128 KiB */
  sim_reset(&stm32_rom_f401re);
  activated = false;
  CHECK(stm32_rom_init(&rom, &io, &stm32_rom_f401re));
  vscp_stm32_boot_init(&boot, NODE_NICKNAME, node_guid, send_fn, NULL, VSCP_STM32_SUM_OF_BLOCKS, &rom);
  target_t t = { &boot, rx_tracking, poll_fn, VSCP_STM32_REBOOT_AFTER_TX };
  static uint8_t image[70 * 1024]; /* sectors 0-4 */
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK_EQ(r.block_count, 512 * 1024 / 256);
  CHECK_EQ(sim.erase_count, 5);
  CHECK(sim.erased[4] && !sim.erased[5]);
  CHECK(flash_holds(image, sizeof image));
}

static void
wrong_chip_is_refused_before_erasing(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  sim.pid = 0x0413; /* an STM32F405 answers */
  uint8_t image[512];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(!r.ok);
  CHECK(reply_last() && reply_last()->type == T_PROGRAM_NACK);
  CHECK_EQ(sim.erase_count, 0);
}

static void
rom_without_read_is_refused(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  sim.no_read = true;
  uint8_t image[512];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  CHECK(!upload(&t, image, sizeof image, &o).ok);
  CHECK_EQ(sim.erase_count, 0);
}

static void
readback_error_is_reported(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  sim.corrupt_reads = 2;
  uint8_t image[1024];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(!r.ok);
  CHECK_EQ(r.blocks_sent, 1);
  CHECK(reply_last() && reply_last()->type == T_PROGRAM_NACK);
}

static void
profiles_are_checked(void)
{
  static const stm32_rom_erase_unit_t unordered[] = { { 1, 1024 }, { 0, 1024 } };
  static const stm32_rom_erase_unit_t odd[]       = { { 0, 1000 } };
  const stm32_rom_profile_t p1 = { 0x410, 0x08000000u, unordered, 2 };
  const stm32_rom_profile_t p2 = { 0x410, 0x08000000u, odd, 1 };
  const stm32_rom_profile_t p3 = { 0x410, 0x20000000u, odd, 1 };
  CHECK(!stm32_rom_init(&rom, &io, &p1));
  CHECK(!stm32_rom_init(&rom, &io, &p2));
  CHECK(!stm32_rom_init(&rom, &io, &p3));
  CHECK(stm32_rom_init(&rom, &io, &stm32_rom_f103c8));
  CHECK_EQ(rom.capacity, 64 * 1024);
}

int
main(void)
{
  static const suite_t suite = { "vscp-stm32-rom-bridge", reset, 3000, make_image, is_committed,
                                 nothing_committed, fail_next, T_PROGRAM_NACK, 120000 };
  run_protocol_suite(&suite);

  printf("-- AN3155 ROM backend\n");
  RUN(erases_only_the_pages_it_writes);
  RUN(legacy_erase_command);
  RUN(sectors_of_different_size);
  RUN(wrong_chip_is_refused_before_erasing);
  RUN(rom_without_read_is_refused);
  RUN(readback_error_is_reported);
  RUN(profiles_are_checked);
  return harness_result("test_stm32_rom");
}
