/*
  Test harness for the VSCP bootloaders. See harness.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "harness.h"

#include <stdlib.h>
#include <string.h>

const uint8_t node_guid[16] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe,
                                0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, NODE_NICKNAME };

int harness_failures = 0;
int harness_checks   = 0;

ev_t replies[REPLY_MAX];
int reply_count = 0;
int reply_total = 0;

int
harness_result(const char *suite)
{
  printf("%s: %d checks, %d failed\n", suite, harness_checks, harness_failures);
  return harness_failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

void
harness_send(void *context, const void *event)
{
  (void) context;
  ++reply_total;
  if (reply_count < REPLY_MAX) {
    memcpy(&replies[reply_count++], event, sizeof(ev_t));
  }
}

void
replies_clear(void)
{
  reply_count = 0;
}

const ev_t *
reply_last(void)
{
  return reply_count ? &replies[reply_count - 1] : NULL;
}

int
replies_of(uint16_t type)
{
  int n = 0;
  for (int i = 0; i < reply_count; ++i) {
    n += replies[i].type == type;
  }
  return n;
}

int
host_send(const target_t *t, uint8_t sender, uint16_t type, const uint8_t *data, uint8_t size, uint64_t now_ms)
{
  ev_t ev;
  memset(&ev, 0, sizeof ev);
  ev.vscp_class = 0;
  ev.type       = type;
  ev.sender     = sender;
  ev.size       = size;
  if (size) {
    memcpy(ev.data, data, size);
  }
  return t->receive(t->boot, &ev, NODE_PAGE, true, now_ms);
}

void
make_enter(uint8_t out[8], uint8_t nickname, uint8_t algorithm, uint16_t page)
{
  out[0] = nickname;
  out[1] = algorithm;
  out[2] = node_guid[0];
  out[3] = node_guid[3];
  out[4] = node_guid[5];
  out[5] = node_guid[7];
  out[6] = (uint8_t) (page >> 8);
  out[7] = (uint8_t) page;
}

uint16_t
crc_ccitt(uint16_t crc, const uint8_t *data, size_t size)
{
  for (size_t i = 0; i < size; ++i) {
    crc ^= (uint16_t) (data[i] << 8);
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000) ? (uint16_t) ((crc << 1) ^ 0x1021) : (uint16_t) (crc << 1);
    }
  }
  return crc;
}

void
fill_pattern(uint8_t *buf, size_t size, uint32_t seed)
{
  uint32_t x = seed * 2654435761u + 1;
  for (size_t i = 0; i < size; ++i) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    buf[i] = (uint8_t) x;
  }
}

upload_opts_t
upload_defaults(void)
{
  upload_opts_t o;
  memset(&o, 0, sizeof o);
  o.mode             = CRC_SUM_OF_BLOCKS;
  o.chunk            = 8;
  o.send_activate    = true;
  o.drop_program_ack = -1;
  o.now_ms           = 1000;
  return o;
}

static uint32_t
be32(const uint8_t *p)
{
  return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static void
put_be32(uint8_t *p, uint32_t v)
{
  p[0] = (uint8_t) (v >> 24);
  p[1] = (uint8_t) (v >> 16);
  p[2] = (uint8_t) (v >> 8);
  p[3] = (uint8_t) v;
}

/* Is the only reply since the clear of this type, from the node? */
static bool
expect_only(uint16_t type)
{
  return reply_count == 1 && replies[0].type == type && replies[0].sender == NODE_NICKNAME &&
         replies[0].vscp_class == 0;
}

#define FAIL(msg)                                                                                                      \
  do {                                                                                                                 \
    r.error = (msg);                                                                                                   \
    free(padded);                                                                                                      \
    return r;                                                                                                          \
  } while (0)

upload_result_t
upload(const target_t *t, const uint8_t *image, size_t size, const upload_opts_t *opts)
{
  upload_result_t r;
  uint8_t *padded = NULL;
  uint64_t now    = opts->now_ms;
  uint8_t d[8];

  memset(&r, 0, sizeof r);

  if (!opts->skip_enter) {
    make_enter(d, NODE_NICKNAME, 0, NODE_PAGE);
    replies_clear();
    host_send(t, HOST_NICKNAME, T_ENTER, d, 8, now++);
    if (!expect_only(T_BOOT_ACK) || replies[0].size != 8) {
      FAIL("ENTER: no BOOT ACK");
    }
  }
  else if (!reply_last() || reply_last()->type != T_BOOT_ACK) {
    FAIL("start: no BOOT ACK");
  }
  r.block_size  = be32(reply_last()->data);
  r.block_count = be32(reply_last()->data + 4);
  if (!r.block_size || r.block_size % opts->chunk) {
    FAIL("ENTER: bad block size");
  }

  const size_t blocks = (size + r.block_size - 1) / r.block_size;
  if (blocks > r.block_count) {
    FAIL("image larger than the node");
  }
  padded = (uint8_t *) malloc(blocks * r.block_size);
  memset(padded, 0xff, blocks * r.block_size);
  memcpy(padded, image, size);

  uint16_t sum = 0, whole = 0xffff;
  for (uint32_t b = 0; b < blocks; ++b) {
    const uint8_t *block = padded + (size_t) b * r.block_size;
    uint8_t start[6];
    put_be32(start, b);
    start[4] = 0; /* memory type: program flash */
    start[5] = 0; /* bank */
    replies_clear();
    host_send(t, HOST_NICKNAME, T_START, start, 6, now++);
    if (!expect_only(T_START_ACK)) {
      FAIL("START: no START ACK");
    }

    for (uint32_t off = 0; off < r.block_size; off += opts->chunk) {
      replies_clear();
      host_send(t, HOST_NICKNAME, T_DATA, block + off, opts->chunk, now++);
      const bool last = off + opts->chunk == r.block_size;
      if (reply_count != (last ? 2 : 1) || replies[0].type != T_CHUNK_ACK) {
        FAIL("DATA: no CHUNK ACK");
      }
      if (last) {
        const uint16_t crc = crc_ccitt(0xffff, block, r.block_size);
        if (replies[1].type != T_BLOCK_ACK || replies[1].size != 6 ||
            ((replies[1].data[0] << 8) | replies[1].data[1]) != crc || be32(replies[1].data + 2) != b) {
          FAIL("DATA: bad BLOCK DATA ACK");
        }
      }
    }

    uint8_t prog[4];
    put_be32(prog, b);
    replies_clear();
    host_send(t, HOST_NICKNAME, T_PROGRAM, prog, 4, now++);
    if (opts->drop_program_ack == (int) b) {
      /* The ACK was lost on the bus: the uploader asks again */
      replies_clear();
      host_send(t, HOST_NICKNAME, T_PROGRAM, prog, 4, now++);
    }
    if (!expect_only(T_PROGRAM_ACK) || replies[0].size != 4 || be32(replies[0].data) != b) {
      FAIL("PROGRAM: no PROGRAM ACK");
    }
    sum   = (uint16_t) (sum + crc_ccitt(0xffff, block, r.block_size));
    whole = crc_ccitt(whole, block, r.block_size);
    ++r.blocks_sent;
  }

  r.activation_crc = opts->mode == CRC_SUM_OF_BLOCKS ? sum : whole;
  if (opts->send_activate) {
    uint8_t act[2] = { (uint8_t) (r.activation_crc >> 8), (uint8_t) r.activation_crc };
    replies_clear();
    r.last_action = host_send(t, HOST_NICKNAME, T_ACTIVATE, act, 2, now++);
    if (!expect_only(T_ACTIVATE_ACK)) {
      FAIL("ACTIVATE: no ACTIVATE ACK");
    }
  }
  r.ok = true;
  free(padded);
  return r;
}
