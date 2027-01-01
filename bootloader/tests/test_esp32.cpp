/*
  Tests of vscp-esp32-ota (vscp::Esp32Ota) on a fake ESP-IDF OTA API.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "esp_ota_ops.h"
#include "protocol_suite.h"
#include "vscp_esp32_ota.hpp"

#include <cstring>
#include <memory>

static std::unique_ptr<vscp::Esp32Ota> ota;
static bool activated;

static void
send_fn(void *ctx, const vscp::Event &e)
{
  ev_t ev;
  memset(&ev, 0, sizeof ev);
  ev.vscp_class = e.vscp_class;
  ev.type       = e.type;
  ev.sender     = e.sender;
  ev.size       = e.size;
  memcpy(ev.data, e.data.data(), 8);
  harness_send(ctx, &ev);
}

static int
rx(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  vscp::Event e{};
  e.vscp_class = ev->vscp_class;
  e.type       = ev->type;
  e.sender     = ev->sender;
  e.size       = ev->size;
  memcpy(e.data.data(), ev->data, 8);
  auto action = static_cast<vscp::Esp32Ota *>(b)->receive(e, page, allow, now);
  activated |= action == vscp::Esp32Ota::Action::RebootAfterTx;
  return static_cast<int>(action);
}

static void
poll_fn(void *b, uint64_t now)
{
  static_cast<vscp::Esp32Ota *>(b)->poll(now);
}

static void
reset(crc_mode_t mode, target_t *t)
{
  fake_ota_reset();
  activated = false;
  std::array<uint8_t, 16> guid;
  memcpy(guid.data(), node_guid, 16);
  ota.reset();
  ota.reset(new vscp::Esp32Ota(NODE_NICKNAME, guid, send_fn, nullptr,
                               mode == CRC_SUM_OF_BLOCKS ? vscp::Esp32Ota::ActivationCrc::SumOfBlocks
                                                         : vscp::Esp32Ota::ActivationCrc::WholeImage));
  t->boot           = ota.get();
  t->receive        = rx;
  t->poll           = poll_fn;
  t->after_activate = static_cast<int>(vscp::Esp32Ota::Action::RebootAfterTx);
}

/* An ESP application image starts with the magic byte 0xE9 */
static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 61);
  image[0] = 0xe9;
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  return activated && fake_ota.boot == 1 && memcmp(fake_ota.data[1], image, size) == 0;
}

static bool
nothing_committed(void)
{
  return fake_ota.boot == 0;
}

static void
fail_next(void)
{
  fake_ota.fail_write = 3;
}

/* ---------------------------------------------------------------- */

static void
boot_ack_advertises_the_ota_slot(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&t, HOST_NICKNAME, T_ENTER, d, 8, 0);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);
  CHECK(replies[0].data[6] == 1 && replies[0].data[7] == 0); /* 65536 / 256 = 256 blocks */
}

static void
no_update_slot_is_refused(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  fake_ota.no_update_slot = 1;
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&t, HOST_NICKNAME, T_ENTER, d, 8, 0);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_NACK);
}

static void
invalid_image_is_refused_on_activate(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[1024];
  make_image(image, sizeof image);
  image[0]          = 0x00; /* no image magic */
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(!r.ok);
  CHECK(reply_last() && reply_last()->type == T_ACTIVATE_NACK);
  CHECK_EQ(fake_ota.boot, 0);
}

static void
abort_releases_the_ota_handle(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[1024];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  o.send_activate = false;
  CHECK(upload(&t, image, sizeof image, &o).ok);
  CHECK_EQ(fake_ota.open, 1);
  host_send(&t, HOST_NICKNAME, T_ABORT, nullptr, 0, 10000);
  CHECK_EQ(fake_ota.open, 0);
  CHECK_EQ(fake_ota.aborts, 1);

  /* The destructor aborts an open session too */
  o.send_activate = false;
  CHECK(upload(&t, image, sizeof image, &o).ok);
  ota.reset();
  CHECK_EQ(fake_ota.open, 0);
}

int
main()
{
  static const suite_t suite = { "vscp-esp32-ota", reset, 3000, make_image, is_committed, nothing_committed,
                                 fail_next, T_PROGRAM_NACK, 30000 };
  run_protocol_suite(&suite);

  printf("-- ESP32 OTA\n");
  RUN(boot_ack_advertises_the_ota_slot);
  RUN(no_update_slot_is_refused);
  RUN(invalid_image_is_refused_on_activate);
  RUN(abort_releases_the_ota_handle);
  ota.reset();
  return harness_result("test_esp32");
}
