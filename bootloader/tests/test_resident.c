/*
  Tests of the portable resident loader core (vscp-boot-resident).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "protocol_suite.h"
#include "vscp_boot_resident.h"

#include <string.h>

#define CAPACITY (16u * 1024u)

static uint8_t flash[CAPACITY];
static bool begun;
static bool committed;
static uint32_t committed_size;
static uint16_t committed_crc;
static int fail_writes; /* fail the n:th write from now (1 = next) */
static int writes;

static bool
fake_begin(void *ctx)
{
  (void) ctx;
  begun     = true;
  committed = false;
  return true;
}

static bool
fake_write(void *ctx, uint32_t offset, const uint8_t *block)
{
  (void) ctx;
  ++writes;
  if (fail_writes && --fail_writes == 0) {
    return false;
  }
  if (!begun || offset % VSCP_BOOT_BLOCK_SIZE || offset + VSCP_BOOT_BLOCK_SIZE > CAPACITY) {
    return false;
  }
  memcpy(flash + offset, block, VSCP_BOOT_BLOCK_SIZE);
  return true;
}

static bool
fake_commit(void *ctx, uint32_t size, uint16_t crc)
{
  (void) ctx;
  committed      = true;
  committed_size = size;
  committed_crc  = crc;
  return true;
}

static const vscp_boot_flash_t fake_flash = { NULL, CAPACITY, fake_begin, fake_write, fake_commit };
static vscp_boot_resident_t boot;

static int
rx(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  return (int) vscp_boot_resident_receive((vscp_boot_resident_t *) b, (const vscp_boot_event_t *) ev, page, allow,
                                          (uint32_t) now);
}

static void
poll_fn(void *b, uint64_t now)
{
  vscp_boot_resident_poll((vscp_boot_resident_t *) b, (uint32_t) now);
}

static void
send_fn(void *ctx, const vscp_boot_event_t *ev)
{
  harness_send(ctx, ev);
}

static void
reset(crc_mode_t mode, target_t *t)
{
  memset(flash, 0xff, sizeof flash);
  begun = committed = false;
  fail_writes = writes = 0;
  CHECK(vscp_boot_resident_init(&boot,
                                NODE_NICKNAME,
                                node_guid,
                                send_fn,
                                NULL,
                                &fake_flash,
                                mode == CRC_SUM_OF_BLOCKS ? VSCP_BOOT_SUM_OF_BLOCKS : VSCP_BOOT_WHOLE_IMAGE));
  t->boot           = &boot;
  t->receive        = rx;
  t->poll           = poll_fn;
  t->after_activate = VSCP_BOOT_RESET_AFTER_TX;
}

static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 7);
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  size_t padded = (size + 255) / 256 * 256;
  for (size_t i = size; i < padded; ++i) {
    if (flash[i] != 0xff) {
      return false;
    }
  }
  return committed && committed_size == padded && memcmp(flash, image, size) == 0;
}

static bool
nothing_committed(void)
{
  return !committed;
}

static void
fail_next(void)
{
  fail_writes = 2;
}

/* ---------------------------------------------------------------- */

static void
crc_matches_the_vscp_library(void)
{
  /* The CRC-CCITT check value of "123456789" with init 0xFFFF is 0x29B1 */
  CHECK_EQ(vscp_boot_crc16(0xffff, (const uint8_t *) "123456789", 9), 0x29b1);
  CHECK_EQ(crc_ccitt(0xffff, (const uint8_t *) "123456789", 9), 0x29b1);
}

static void
init_checks_its_arguments(void)
{
  vscp_boot_flash_t bad = fake_flash;
  CHECK(!vscp_boot_resident_init(NULL, 1, node_guid, send_fn, NULL, &fake_flash, VSCP_BOOT_SUM_OF_BLOCKS));
  CHECK(!vscp_boot_resident_init(&boot, 1, node_guid, NULL, NULL, &fake_flash, VSCP_BOOT_SUM_OF_BLOCKS));
  bad.capacity = 1000; /* not whole blocks */
  CHECK(!vscp_boot_resident_init(&boot, 1, node_guid, send_fn, NULL, &bad, VSCP_BOOT_SUM_OF_BLOCKS));
  bad          = fake_flash;
  bad.commit   = NULL;
  CHECK(!vscp_boot_resident_init(&boot, 1, node_guid, send_fn, NULL, &bad, VSCP_BOOT_SUM_OF_BLOCKS));
  /* A failed init leaves a loader that ignores everything */
  ev_t ev = { 0, T_CHECK, HOST_NICKNAME, 0, { 0 } };
  CHECK_EQ(vscp_boot_resident_receive(&boot, (const vscp_boot_event_t *) &ev, 0, true, 0), VSCP_BOOT_IGNORED);
}

static void
boot_ack_advertises_the_application_area(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&t, HOST_NICKNAME, T_ENTER, d, 8, 0);
  CHECK(reply_count == 1);
  const uint8_t expect[8] = { 0, 0, 1, 0, 0, 0, CAPACITY / 256 >> 8, (uint8_t) (CAPACITY / 256) };
  CHECK(memcmp(replies[0].data, expect, 8) == 0);
}

static void
handoff_from_the_application(void)
{
  /* The application got ENTER, stored the request, reset; the loader starts the session */
  uint8_t d[8];
  ev_t ev;
  memset(&ev, 0, sizeof ev);
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  ev.type   = T_ENTER;
  ev.sender = HOST_NICKNAME;
  ev.size   = 8;
  memcpy(ev.data, d, 8);
  CHECK(vscp_boot_is_enter_for((const vscp_boot_event_t *) &ev, NODE_NICKNAME, node_guid, NODE_PAGE));
  CHECK(!vscp_boot_is_enter_for((const vscp_boot_event_t *) &ev, NODE_NICKNAME, node_guid, NODE_PAGE + 1));
  ev.data[1] = 1;
  CHECK(!vscp_boot_is_enter_for((const vscp_boot_event_t *) &ev, NODE_NICKNAME, node_guid, NODE_PAGE));

  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  replies_clear();
  vscp_boot_resident_start(&boot, HOST_NICKNAME, 500);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);

  uint8_t image[1000];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  o.skip_enter    = true;
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK(is_committed(image, sizeof image));
  CHECK_EQ(committed_crc, r.activation_crc);
}

static void
handoff_without_the_uploader_nickname(void)
{
  /* An application that stores only the boot flag: the first START names the owner */
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  replies_clear();
  vscp_boot_resident_start(&boot, VSCP_BOOT_OWNER_ANY, 0);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);

  /* DATA or PROGRAM from anyone before that is ignored */
  uint8_t chunk[8] = { 0 };
  replies_clear();
  CHECK_EQ(host_send(&t, 0x77, T_DATA, chunk, 8, 1), VSCP_BOOT_IGNORED);
  CHECK_EQ(reply_count, 0);

  uint8_t image[700];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  o.skip_enter      = true;
  replies_clear();
  replies[0].type = T_BOOT_ACK; /* the uploader saw the BOOT ACK above */
  memcpy(replies[0].data, (const uint8_t[]){ 0, 0, 1, 0, 0, 0, 0, CAPACITY / 256 }, 8);
  reply_count       = 1;
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK(is_committed(image, sizeof image));
  CHECK_EQ(boot.owner, HOST_NICKNAME);

  /* Another node's ENTER after the owner is known is refused */
  reset(CRC_SUM_OF_BLOCKS, &t);
  vscp_boot_resident_start(&boot, VSCP_BOOT_OWNER_ANY, 0);
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&t, 0x33, T_ENTER, d, 8, 1); /* ENTER names the owner too */
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);
  CHECK(boot.owner_known && boot.owner == 0x33);
  replies_clear();
  host_send(&t, 0x34, T_ENTER, d, 8, 2);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_NACK);
}

static void
millisecond_counter_may_wrap(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  vscp_boot_resident_start(&boot, HOST_NICKNAME, 0xfffffff0u);
  /* 0x20 ms later, after the wrap: still active */
  replies_clear();
  host_send(&t, HOST_NICKNAME, T_CHECK, NULL, 0, 0x10);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);
}

static void
image_larger_than_the_area_is_refused(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  static uint8_t big[CAPACITY + 1];
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, big, sizeof big, &o);
  CHECK(!r.ok); /* the uploader sees the block count in the BOOT ACK */

  /* A START past the last block is refused too */
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  host_send(&t, HOST_NICKNAME, T_ENTER, d, 8, 0);
  boot.next_block = CAPACITY / 256;
  uint8_t start[6] = { 0, 0, 0, CAPACITY / 256, 0, 0 };
  replies_clear();
  host_send(&t, HOST_NICKNAME, T_START, start, 6, 1);
  CHECK(reply_count == 1 && replies[0].type == T_START_NACK);
}

int
main(void)
{
  static const suite_t suite = {
    "vscp-boot-resident", reset, 3000, make_image, is_committed, nothing_committed, fail_next, T_PROGRAM_NACK,
    VSCP_BOOT_SESSION_TIMEOUT_MS
  };
  run_protocol_suite(&suite);

  printf("-- vscp-boot-resident specific\n");
  RUN(crc_matches_the_vscp_library);
  RUN(init_checks_its_arguments);
  RUN(boot_ack_advertises_the_application_area);
  RUN(handoff_from_the_application);
  RUN(handoff_without_the_uploader_nickname);
  RUN(millisecond_counter_may_wrap);
  RUN(image_larger_than_the_area_is_refused);
  return harness_result("test_resident");
}
