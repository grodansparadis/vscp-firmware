/*
  Tests of the STM32F103 resident loaders, vscp-stm32f103-boot-c and (when
  built as C++ with STM32_CPP) vscp-stm32f103-boot, on a fake HAL whose
  flash is mapped at the real address 0x08000000.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "protocol_suite.h"
#include "stm32f1xx_hal.h"

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#define APP_BASE      0x08004000u
#define METADATA_BASE 0x0800fc00u
#define APP_SIZE      (METADATA_BASE - APP_BASE)

static bool activated;

#ifdef STM32_CPP
/* ---- C++: vscp::Stm32Boot ---- */
#include "stm32f103_flash.hpp"
#include "vscp_stm32_boot.hpp"

#include <memory>

#define SUITE_NAME "vscp-stm32f103-boot (C++)"
static std::unique_ptr<vscp::Stm32Boot> boot;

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
  auto action = static_cast<vscp::Stm32Boot *>(b)->receive(e, page, allow, now);
  activated |= action == vscp::Stm32Boot::Action::RebootAfterTx;
  return static_cast<int>(action);
}

static void
poll_fn(void *b, uint64_t now)
{
  static_cast<vscp::Stm32Boot *>(b)->poll(now);
}

static void
new_boot(crc_mode_t mode, target_t *t)
{
  std::array<uint8_t, 16> guid;
  memcpy(guid.data(), node_guid, 16);
  boot.reset();
  boot.reset(new vscp::Stm32Boot(NODE_NICKNAME, guid, send_fn, nullptr,
                                 mode == CRC_SUM_OF_BLOCKS ? vscp::Stm32Boot::ActivationCrc::SumOfBlocks
                                                           : vscp::Stm32Boot::ActivationCrc::WholeImage));
  t->boot           = boot.get();
  t->after_activate = static_cast<int>(vscp::Stm32Boot::Action::RebootAfterTx);
}

static bool
application_valid(void)
{
  return vscp::Stm32Flash::application_valid();
}

[[noreturn]] static void
jump(void)
{
  vscp::Stm32Flash::jump_to_application();
}

#else
/* ---- C: vscp_stm32_boot ---- */
#include "target_adapter.h"
#include "vscp_stm32_boot.h"

#define SUITE_NAME "vscp-stm32f103-boot-c"
TARGET_ADAPTER(vscp_stm32)
static vscp_stm32_boot_t boot_c;

static int
rx_tracking(void *b, const ev_t *ev, uint16_t page, bool allow, uint64_t now)
{
  int action = rx(b, ev, page, allow, now);
  activated |= action == VSCP_STM32_REBOOT_AFTER_TX;
  return action;
}

static void
new_boot(crc_mode_t mode, target_t *t)
{
  vscp_stm32_boot_init(&boot_c, NODE_NICKNAME, node_guid, send_fn, NULL,
                       mode == CRC_SUM_OF_BLOCKS ? VSCP_STM32_SUM_OF_BLOCKS : VSCP_STM32_WHOLE_IMAGE);
  t->boot           = &boot_c;
  t->after_activate = VSCP_STM32_REBOOT_AFTER_TX;
}

static bool
application_valid(void)
{
  return vscp_stm32_application_valid();
}

static _Noreturn void
jump(void)
{
  vscp_stm32_jump_to_application();
}

#define rx rx_tracking
#endif

/* ---- Common ---- */

static jmp_buf jumped;
static uint32_t jump_stack, jump_reset;

void
vscp_stm32_host_branch(uint32_t stack, uint32_t reset)
{
  jump_stack = stack;
  jump_reset = reset;
  longjmp(jumped, 1);
}

static void
erase_flash(void)
{
  memset(fake_flash(), 0xff, FAKE_FLASH_SIZE);
  fake_flash_fail_erase = fake_flash_fail_program = 0;
  fake_flash_erases                               = 0;
}

static void
reset(crc_mode_t mode, target_t *t)
{
  erase_flash();
  activated = false;
  new_boot(mode, t);
  t->receive = rx;
  t->poll    = poll_fn;
}

static void
put32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t) v;
  p[1] = (uint8_t) (v >> 8);
  p[2] = (uint8_t) (v >> 16);
  p[3] = (uint8_t) (v >> 24);
}

/* A Cortex-M3 image: initial stack in SRAM, Thumb reset handler inside the image */
static void
make_image(uint8_t *image, size_t size)
{
  fill_pattern(image, size, 9);
  put32(image, 0x20005000);
  put32(image + 4, APP_BASE + 0x101);
}

static bool
flash_holds(const uint8_t *image, size_t size)
{
  return memcmp(fake_flash() + (APP_BASE - FAKE_FLASH_BASE), image, size) == 0;
}

static bool
is_committed(const uint8_t *image, size_t size)
{
  return activated && application_valid() && flash_holds(image, size);
}

static bool
nothing_committed(void)
{
  return !application_valid();
}

static void
fail_next(void)
{
  fake_flash_fail_program = 200;
}

static uint32_t
meta32(uint32_t off)
{
  uint32_t v;
  memcpy(&v, fake_flash() + (METADATA_BASE - FAKE_FLASH_BASE) + off, 4);
  return v;
}

/* ---------------------------------------------------------------- */

static void
metadata_is_written_on_activate(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[3000];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK_EQ(r.block_count, APP_SIZE / 256);
  CHECK_EQ(meta32(0), 3072); /* whole blocks */
  CHECK_EQ(meta32(8) & 0xffff, 0xa53c);
  CHECK(application_valid());
}

static void
old_image_is_invalidated_by_the_first_program(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[2048];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  CHECK(upload(&t, image, sizeof image, &o).ok);
  CHECK(application_valid());

  /* A new session: the old image stays valid until the first PROGRAM */
  activated = false;
  new_boot(CRC_SUM_OF_BLOCKS, &t);
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  host_send(&t, HOST_NICKNAME, T_ENTER, d, 8, 0);
  CHECK(application_valid());
  o.send_activate = false;
  o.skip_enter    = true;
  CHECK(upload(&t, image, 256, &o).ok);
  CHECK(!application_valid());
}

static void
bad_vectors_are_refused_on_activate(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[1024];
  make_image(image, sizeof image);
  put32(image + 4, APP_BASE + 0x100); /* not Thumb */
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(!r.ok);
  CHECK(reply_last() && reply_last()->type == T_ACTIVATE_NACK);
  CHECK(!application_valid());

  reset(CRC_SUM_OF_BLOCKS, &t);
  make_image(image, sizeof image);
  put32(image, 0x20006000); /* stack outside the 20 KiB SRAM */
  CHECK(!upload(&t, image, sizeof image, &o).ok);

  reset(CRC_SUM_OF_BLOCKS, &t);
  make_image(image, sizeof image);
  put32(image + 4, APP_BASE + 0x2001); /* reset handler past the image */
  CHECK(!upload(&t, image, sizeof image, &o).ok);
}

static void
corrupt_flash_is_not_started(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[2048];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  CHECK(upload(&t, image, sizeof image, &o).ok);
  CHECK(application_valid());
  fake_flash()[(APP_BASE - FAKE_FLASH_BASE) + 1500] ^= 0x10; /* CRC-32 no longer matches */
  CHECK(!application_valid());
}

static void
largest_image_fits(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  static uint8_t image[APP_SIZE];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(r.ok);
  CHECK_EQ(r.blocks_sent, 188);
  CHECK(application_valid());
  CHECK_EQ(fake_flash_erases, 1 + APP_SIZE / 1024); /* metadata page + every application page */
  CHECK(!fake_flash_unlocked);                       /* locked again after every operation */
}

static void
jump_sets_the_vector_table(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  uint8_t image[1024];
  make_image(image, sizeof image);
  upload_opts_t o = upload_defaults();
  CHECK(upload(&t, image, sizeof image, &o).ok);
  fake_scb.VTOR = 0;
  if (!setjmp(jumped)) {
    jump();
  }
  CHECK_EQ(fake_scb.VTOR, APP_BASE);
  CHECK_EQ(jump_stack, 0x20005000);
  CHECK_EQ(jump_reset, APP_BASE + 0x101);
}

static void
erase_failure_is_reported(void)
{
  target_t t;
  reset(CRC_SUM_OF_BLOCKS, &t);
  fake_flash_fail_erase = 2; /* the first application page */
  uint8_t image[1024];
  make_image(image, sizeof image);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&t, image, sizeof image, &o);
  CHECK(!r.ok);
  CHECK(reply_last() && reply_last()->type == T_PROGRAM_NACK);
}

int
main(void)
{
  if (!fake_flash_map()) {
    printf("SKIP: address 0x08000000 is not free in this process\n");
    return 77;
  }
  static const suite_t suite = { SUITE_NAME, reset, 3000, make_image, is_committed, nothing_committed, fail_next,
                                 T_PROGRAM_NACK, 30000 };
  run_protocol_suite(&suite);

  printf("-- STM32F103 flash\n");
  RUN(metadata_is_written_on_activate);
  RUN(old_image_is_invalidated_by_the_first_program);
  RUN(bad_vectors_are_refused_on_activate);
  RUN(corrupt_flash_is_not_started);
  RUN(largest_image_fits);
  RUN(jump_sets_the_vector_table);
  RUN(erase_failure_is_reported);
  return harness_result(SUITE_NAME);
}
