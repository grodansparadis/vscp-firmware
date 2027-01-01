/*
  Protocol tests that every loader in this folder must pass. See protocol_suite.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "protocol_suite.h"

#include <stdlib.h>
#include <string.h>

static const suite_t *S;
static target_t T;
static uint8_t *image;

static void
fresh(crc_mode_t mode)
{
  memset(&T, 0, sizeof T);
  S->reset(mode, &T);
  replies_clear();
}

static void
enter(void)
{
  uint8_t d[8];
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_ENTER, d, 8, 1000);
}

static void
start_block(uint32_t block, uint64_t now)
{
  uint8_t d[6] = { (uint8_t) (block >> 24), (uint8_t) (block >> 16), (uint8_t) (block >> 8), (uint8_t) block, 0, 0 };
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_START, d, 6, now);
}

/* ---------------------------------------------------------------- */

static void
full_upload_sum_of_blocks(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&T, image, S->image_size, &o);
  if (!r.ok) {
    fprintf(stderr, "  upload failed: %s\n", r.error);
  }
  CHECK(r.ok);
  CHECK_EQ(r.block_size, 256);
  CHECK_EQ(r.blocks_sent, (S->image_size + 255) / 256);
  CHECK_EQ(r.last_action, T.after_activate);
  CHECK(S->committed(image, S->image_size));
}

static void
full_upload_whole_image_crc(void)
{
  fresh(CRC_WHOLE_IMAGE);
  upload_opts_t o = upload_defaults();
  o.mode          = CRC_WHOLE_IMAGE;
  upload_result_t r = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);
  CHECK(S->committed(image, S->image_size));
}

static void
enter_for_other_nodes_is_ignored(void)
{
  uint8_t d[8];
  fresh(CRC_SUM_OF_BLOCKS);

  make_enter(d, NODE_NICKNAME + 1, 0, NODE_PAGE); /* other nickname */
  CHECK_EQ(host_send(&T, HOST_NICKNAME, T_ENTER, d, 8, 1000), 0);
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE + 1); /* other page */
  CHECK_EQ(host_send(&T, HOST_NICKNAME, T_ENTER, d, 8, 1000), 0);
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  d[4] ^= 1; /* other GUID */
  CHECK_EQ(host_send(&T, HOST_NICKNAME, T_ENTER, d, 8, 1000), 0);
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  CHECK_EQ(host_send(&T, HOST_NICKNAME, T_ENTER, d, 7, 1000), 0); /* short */
  CHECK_EQ(reply_count, 0);

  /* Not active, so the rest of the protocol is ignored */
  start_block(0, 1001);
  CHECK_EQ(reply_count, 0);
}

static void
enter_is_refused(void)
{
  uint8_t d[8];
  ev_t ev;
  fresh(CRC_SUM_OF_BLOCKS);

  make_enter(d, NODE_NICKNAME, 1, NODE_PAGE); /* another algorithm */
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_ENTER, d, 8, 1000);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_NACK);

  /* The local decision says no */
  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  memset(&ev, 0, sizeof ev);
  ev.type   = T_ENTER;
  ev.sender = HOST_NICKNAME;
  ev.size   = 8;
  memcpy(ev.data, d, 8);
  replies_clear();
  T.receive(T.boot, &ev, NODE_PAGE, false, 1000);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_NACK);

  /* Other classes are not for the loader */
  ev.vscp_class = 512;
  replies_clear();
  CHECK_EQ(T.receive(T.boot, &ev, NODE_PAGE, true, 1000), 0);
  CHECK_EQ(reply_count, 0);
}

static void
one_owner_per_session(void)
{
  uint8_t d[8];
  fresh(CRC_SUM_OF_BLOCKS);
  enter();
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);

  make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
  replies_clear();
  host_send(&T, HOST_NICKNAME + 7, T_ENTER, d, 8, 1001);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_NACK);

  /* Events from another node are ignored */
  uint8_t start[6] = { 0 };
  replies_clear();
  CHECK_EQ(host_send(&T, HOST_NICKNAME + 7, T_START, start, 6, 1002), 0);
  CHECK_EQ(reply_count, 0);

  /* The owner may repeat ENTER (its BOOT ACK was lost) */
  enter();
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);
}

static void
check_repeats_the_boot_ack(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  enter();
  ev_t first = replies[0];
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_CHECK, NULL, 0, 1001);
  CHECK(reply_count == 1 && replies[0].type == T_BOOT_ACK);
  CHECK(memcmp(replies[0].data, first.data, 8) == 0);
}

static void
start_is_checked(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  enter();

  start_block(1, 1001); /* blocks come in order */
  CHECK(reply_count == 1 && replies[0].type == T_START_NACK);

  uint8_t d[6] = { 0, 0, 0, 0, 1, 0 }; /* memory type 1 is not supported */
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_START, d, 6, 1002);
  CHECK(reply_count == 1 && replies[0].type == T_START_NACK);

  d[4] = 0;
  d[5] = 1; /* bank 1 */
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_START, d, 6, 1003);
  CHECK(reply_count == 1 && replies[0].type == T_START_NACK);

  replies_clear();
  host_send(&T, HOST_NICKNAME, T_START, d, 3, 1004); /* too short */
  CHECK(reply_count == 1 && replies[0].type == T_START_NACK);

  replies_clear();
  host_send(&T, HOST_NICKNAME, T_START, d, 4, 1005); /* 4 bytes is fine */
  CHECK(reply_count == 1 && replies[0].type == T_START_ACK);
}

static void
data_is_checked(void)
{
  uint8_t chunk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
  fresh(CRC_SUM_OF_BLOCKS);
  enter();

  replies_clear();
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 8, 1001); /* before START */
  CHECK(reply_count == 1 && replies[0].type == T_CHUNK_NACK);

  start_block(0, 1002);
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 0, 1003); /* empty */
  CHECK(reply_count == 1 && replies[0].type == T_CHUNK_NACK);

  /* 252 bytes, then 8 more do not fit in the block */
  for (int i = 0; i < 63; ++i) {
    host_send(&T, HOST_NICKNAME, T_DATA, chunk, 4, 1004);
  }
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 8, 1005);
  CHECK(reply_count == 1 && replies[0].type == T_CHUNK_NACK);

  /* Chunks of any size fill the block */
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 4, 1006);
  CHECK(reply_count == 2 && replies[0].type == T_CHUNK_ACK && replies[1].type == T_BLOCK_ACK);
}

static void
program_needs_a_full_block(void)
{
  uint8_t chunk[8] = { 0 };
  uint8_t prog[4]  = { 0, 0, 0, 0 };
  fresh(CRC_SUM_OF_BLOCKS);
  enter();
  start_block(0, 1001);
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 8, 1002);
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_PROGRAM, prog, 4, 1003);
  CHECK(reply_count == 1 && replies[0].type == T_PROGRAM_NACK);
  CHECK(replies[0].size == 5 && replies[0].data[0] == 1);

  replies_clear();
  host_send(&T, HOST_NICKNAME, T_PROGRAM, prog, 2, 1004); /* wrong size */
  CHECK(reply_count == 1 && replies[0].type == T_PROGRAM_NACK);
  CHECK(S->nothing_committed());
}

static void
lost_program_ack_is_repeated(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  upload_opts_t o    = upload_defaults();
  o.drop_program_ack = 0;
  upload_result_t r  = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);
  CHECK(S->committed(image, S->image_size));
}

static void
wrong_activation_crc_is_refused(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  upload_opts_t o   = upload_defaults();
  o.send_activate   = false;
  upload_result_t r = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);

  uint8_t act[2] = { (uint8_t) ((r.activation_crc ^ 0x1234) >> 8), (uint8_t) (r.activation_crc ^ 0x1234) };
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_ACTIVATE, act, 2, 5000);
  CHECK(reply_count == 1 && replies[0].type == T_ACTIVATE_NACK);
  CHECK(S->nothing_committed());

  /* The right CRC still works after a NACK */
  act[0] = (uint8_t) (r.activation_crc >> 8);
  act[1] = (uint8_t) r.activation_crc;
  replies_clear();
  int action = host_send(&T, HOST_NICKNAME, T_ACTIVATE, act, 2, 5001);
  CHECK(reply_count == 1 && replies[0].type == T_ACTIVATE_ACK);
  CHECK_EQ(action, T.after_activate);
  CHECK(S->committed(image, S->image_size));

  /* The ACK was lost: a repeated ACTIVATE gets another */
  replies_clear();
  action = host_send(&T, HOST_NICKNAME, T_ACTIVATE, act, 2, 5002);
  CHECK(reply_count == 1 && replies[0].type == T_ACTIVATE_ACK);

  /* After that, nothing else is handled */
  start_block(0, 5003);
  CHECK_EQ(reply_count, 0);
}

static void
without_activate_nothing_is_committed(void)
{
  /* What VSCP Works and CBootDevice_VSCP do today: no ACTIVATE */
  fresh(CRC_SUM_OF_BLOCKS);
  upload_opts_t o   = upload_defaults();
  o.send_activate   = false;
  upload_result_t r = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);
  CHECK(S->nothing_committed());
}

static void
abort_ends_the_session(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  enter();
  start_block(0, 1001);
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_ABORT, NULL, 0, 1002);
  CHECK(reply_count == 1 && replies[0].type == T_ABORT_ACK);
  start_block(0, 1003);
  CHECK_EQ(reply_count, 0);

  /* A new session starts from block 0 */
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);
  CHECK(S->committed(image, S->image_size));
}

static void
inactive_session_times_out(void)
{
  fresh(CRC_SUM_OF_BLOCKS);
  enter(); /* at 1000 ms */
  start_block(0, 1000 + S->timeout_ms - 1);
  CHECK(reply_count == 1 && replies[0].type == T_START_ACK);

  T.poll(T.boot, 1000 + 2 * (uint64_t) S->timeout_ms);
  uint8_t chunk[8] = { 0 };
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_DATA, chunk, 8, 1000 + 2 * (uint64_t) S->timeout_ms + 1);
  CHECK_EQ(reply_count, 0);

  /* A late event ends the session too, without poll() */
  enter();
  replies_clear();
  host_send(&T, HOST_NICKNAME, T_CHECK, NULL, 0, 1000 + S->timeout_ms + 5);
  CHECK_EQ(reply_count, 0);
}

static void
backend_failure_is_reported(void)
{
  if (!S->fail_next) {
    return;
  }
  fresh(CRC_SUM_OF_BLOCKS);
  S->fail_next();
  upload_opts_t o   = upload_defaults();
  upload_result_t r = upload(&T, image, S->image_size, &o);
  CHECK(!r.ok);
  const ev_t *last = reply_last();
  CHECK(last && last->type == S->fail_reply);
  CHECK(S->nothing_committed());

  /* The session was ended; a new one works */
  r = upload(&T, image, S->image_size, &o);
  CHECK(r.ok);
  CHECK(S->committed(image, S->image_size));
}

void
run_protocol_suite(const suite_t *s)
{
  S     = s;
  image = (uint8_t *) malloc(s->image_size);
  s->make_image(image, s->image_size);
  printf("-- %s\n", s->name);

  RUN(full_upload_sum_of_blocks);
  RUN(full_upload_whole_image_crc);
  RUN(enter_for_other_nodes_is_ignored);
  RUN(enter_is_refused);
  RUN(one_owner_per_session);
  RUN(check_repeats_the_boot_ack);
  RUN(start_is_checked);
  RUN(data_is_checked);
  RUN(program_needs_a_full_block);
  RUN(lost_program_ack_is_repeated);
  RUN(wrong_activation_crc_is_refused);
  RUN(without_activate_nothing_is_committed);
  RUN(abort_ends_the_session);
  RUN(inactive_session_times_out);
  RUN(backend_failure_is_reported);

  free(image);
}
