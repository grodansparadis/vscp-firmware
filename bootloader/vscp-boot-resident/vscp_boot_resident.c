/*
  VSCP bootloader, algorithm 0x00, for a resident loader. See vscp_boot_resident.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "vscp_boot_resident.h"

#include <string.h>

/* CLASS1.PROTOCOL types of the VSCP bootloader */
enum {
  TYPE_ENTER         = 12,
  TYPE_BOOT_ACK      = 13,
  TYPE_BOOT_NACK     = 14,
  TYPE_START         = 15,
  TYPE_DATA          = 16,
  TYPE_BLOCK_ACK     = 17,
  TYPE_PROGRAM       = 19,
  TYPE_PROGRAM_ACK   = 20,
  TYPE_PROGRAM_NACK  = 21,
  TYPE_ACTIVATE      = 22,
  TYPE_ACTIVATE_ACK  = 48,
  TYPE_ACTIVATE_NACK = 49,
  TYPE_START_ACK     = 50,
  TYPE_START_NACK    = 51,
  TYPE_CHUNK_ACK     = 52,
  TYPE_CHUNK_NACK    = 53,
  TYPE_CHECK         = 54,
  TYPE_ABORT         = 55,
  TYPE_ABORT_ACK     = 56
};

static uint32_t
read_be32(const uint8_t *p)
{
  return ((uint32_t) p[0] << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];
}

static void
write_be32(uint8_t *p, uint32_t value)
{
  p[0] = (uint8_t) (value >> 24);
  p[1] = (uint8_t) (value >> 16);
  p[2] = (uint8_t) (value >> 8);
  p[3] = (uint8_t) value;
}

uint16_t
vscp_boot_crc16(uint16_t crc, const uint8_t *data, size_t size)
{
  size_t i;
  uint8_t bit;
  for (i = 0; i < size; ++i) {
    crc ^= (uint16_t) ((uint16_t) data[i] << 8);
    for (bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000u) ? (uint16_t) ((uint16_t) (crc << 1) ^ 0x1021u) : (uint16_t) (crc << 1);
    }
  }
  return crc;
}

static uint32_t
block_count(const vscp_boot_resident_t *boot)
{
  return boot->flash->capacity / VSCP_BOOT_BLOCK_SIZE;
}

static uint16_t
activation_crc(const vscp_boot_resident_t *boot)
{
  return boot->mode == VSCP_BOOT_SUM_OF_BLOCKS ? boot->sum : boot->image_crc;
}

static void
reply(vscp_boot_resident_t *boot, uint16_t type, const uint8_t *data, uint8_t size)
{
  vscp_boot_event_t out;
  memset(&out, 0, sizeof out);
  out.vscp_class = 0;
  out.type       = type;
  out.sender     = boot->nickname;
  out.size       = size;
  if (size) {
    memcpy(out.data, data, size);
  }
  boot->send(boot->send_context, &out);
}

/* Reply to ENTER and CHECK: block size and number of blocks, big-endian */
static void
advertise(vscp_boot_resident_t *boot)
{
  uint8_t response[8];
  write_be32(response, VSCP_BOOT_BLOCK_SIZE);
  write_be32(response + 4, block_count(boot));
  reply(boot, TYPE_BOOT_ACK, response, sizeof response);
}

bool
vscp_boot_resident_init(vscp_boot_resident_t *boot,
                        uint8_t nickname,
                        const uint8_t guid[16],
                        vscp_boot_send_fn send,
                        void *send_context,
                        const vscp_boot_flash_t *flash,
                        vscp_boot_crc_mode_t mode)
{
  if (!boot) {
    return false;
  }
  memset(boot, 0, sizeof *boot);
  boot->image_crc = 0xffff;
  if (!guid || !send || !flash || !flash->begin || !flash->write || !flash->commit || !flash->capacity ||
      (flash->capacity % VSCP_BOOT_BLOCK_SIZE)) {
    return false;
  }
  boot->nickname     = nickname;
  boot->send         = send;
  boot->send_context = send_context;
  boot->flash        = flash;
  boot->mode         = mode;
  memcpy(boot->guid, guid, sizeof boot->guid);
  return true;
}

void
vscp_boot_resident_abort(vscp_boot_resident_t *boot)
{
  if (boot->reset_pending) {
    return;
  }
  boot->active     = false;
  boot->writing    = false;
  boot->receiving  = false;
  boot->next_block = 0;
  boot->used       = 0;
  boot->sum        = 0;
  boot->image_crc  = 0xffff;
}

void
vscp_boot_resident_poll(vscp_boot_resident_t *boot, uint32_t now_ms)
{
  /* Unsigned subtraction: right also when the counter has wrapped */
  if (boot->active && (uint32_t) (now_ms - boot->last_ms) >= VSCP_BOOT_SESSION_TIMEOUT_MS) {
    vscp_boot_resident_abort(boot);
  }
}

void
vscp_boot_resident_start(vscp_boot_resident_t *boot, uint16_t owner, uint32_t now_ms)
{
  if (boot->reset_pending || !boot->flash) {
    return;
  }
  if (!boot->active) {
    boot->active      = true;
    boot->owner_known = owner < VSCP_BOOT_OWNER_ANY;
    boot->owner       = (uint8_t) owner;
  }
  else if (!boot->owner_known && owner < VSCP_BOOT_OWNER_ANY) {
    boot->owner_known = true;
    boot->owner       = (uint8_t) owner;
  }
  boot->last_ms = now_ms;
  advertise(boot);
}

bool
vscp_boot_is_enter_for(const vscp_boot_event_t *event, uint8_t nickname, const uint8_t guid[16], uint16_t page)
{
  const uint8_t *d = event->data;
  return event->vscp_class == 0 && event->type == TYPE_ENTER && event->size == 8 && d[0] == nickname && d[1] == 0 &&
         d[2] == guid[0] && d[3] == guid[3] && d[4] == guid[5] && d[5] == guid[7] && d[6] == (uint8_t) (page >> 8) &&
         d[7] == (uint8_t) page;
}

vscp_boot_action_t
vscp_boot_resident_receive(vscp_boot_resident_t *boot,
                           const vscp_boot_event_t *event,
                           uint16_t page,
                           bool allow_enter,
                           uint32_t now_ms)
{
  const uint8_t *data = event->data;

  vscp_boot_resident_poll(boot, now_ms);
  if (!boot->flash || event->vscp_class != 0 || event->size > sizeof event->data) {
    return VSCP_BOOT_IGNORED;
  }

  /* Committed: only a repeated ACTIVATE (its ACK was lost) is answered */
  if (boot->reset_pending) {
    if (event->sender == boot->owner && event->type == TYPE_ACTIVATE && event->size == 2 &&
        (uint16_t) (((uint16_t) data[0] << 8) | data[1]) == activation_crc(boot)) {
      reply(boot, TYPE_ACTIVATE_ACK, NULL, 0);
      return VSCP_BOOT_RESET_AFTER_TX;
    }
    return VSCP_BOOT_IGNORED;
  }

  if (event->type == TYPE_ENTER) {
    if (event->size != 8 || data[0] != boot->nickname || data[2] != boot->guid[0] || data[3] != boot->guid[3] ||
        data[4] != boot->guid[5] || data[5] != boot->guid[7] || data[6] != (uint8_t) (page >> 8) ||
        data[7] != (uint8_t) page) {
      return VSCP_BOOT_IGNORED; /* For another node */
    }
    if (data[1] != 0 || !allow_enter || (boot->active && boot->owner_known && event->sender != boot->owner)) {
      reply(boot, TYPE_BOOT_NACK, NULL, 0);
      return VSCP_BOOT_HANDLED;
    }
    vscp_boot_resident_start(boot, event->sender, now_ms);
    return VSCP_BOOT_HANDLED;
  }

  if (!boot->active) {
    return VSCP_BOOT_IGNORED;
  }
  /* Started without a known uploader: the first START or CHECK names it */
  if (!boot->owner_known && (event->type == TYPE_START || event->type == TYPE_CHECK)) {
    boot->owner_known = true;
    boot->owner       = event->sender;
  }
  if (!boot->owner_known || event->sender != boot->owner) {
    return VSCP_BOOT_IGNORED;
  }

  switch (event->type) {

    case TYPE_CHECK:
      advertise(boot);
      break;

    case TYPE_ABORT:
      vscp_boot_resident_abort(boot);
      reply(boot, TYPE_ABORT_ACK, NULL, 0);
      break;

    case TYPE_START:
      /* Blocks come in order; memory type and bank must be 0 (or left out) */
      if (event->size < 4 || event->size > 6 || read_be32(data) != boot->next_block ||
          boot->next_block >= block_count(boot) || (event->size >= 5 && data[4] != 0) ||
          (event->size == 6 && data[5] != 0)) {
        reply(boot, TYPE_START_NACK, NULL, 0);
        break;
      }
      boot->used      = 0;
      boot->receiving = true;
      reply(boot, TYPE_START_ACK, NULL, 0);
      break;

    case TYPE_DATA:
      if (!boot->receiving || !event->size || event->size > VSCP_BOOT_BLOCK_SIZE - boot->used) {
        reply(boot, TYPE_CHUNK_NACK, NULL, 0);
        break;
      }
      memcpy(boot->block + boot->used, data, event->size);
      boot->used = (uint16_t) (boot->used + event->size);
      reply(boot, TYPE_CHUNK_ACK, NULL, 0);
      if (boot->used == VSCP_BOOT_BLOCK_SIZE) {
        /* The block is complete: its CRC and number, for the uploader to check */
        uint8_t response[6];
        const uint16_t crc = vscp_boot_crc16(0xffff, boot->block, VSCP_BOOT_BLOCK_SIZE);
        response[0]        = (uint8_t) (crc >> 8);
        response[1]        = (uint8_t) crc;
        write_be32(response + 2, boot->next_block);
        reply(boot, TYPE_BLOCK_ACK, response, sizeof response);
      }
      break;

    case TYPE_PROGRAM: {
      const uint32_t index = event->size == 4 ? read_be32(data) : boot->next_block;
      uint8_t failure[5];
      failure[0] = 1;
      write_be32(failure + 1, index);
      /* The ACK of the last PROGRAM was lost: confirm it again, without writing */
      if (event->size == 4 && !boot->receiving && boot->next_block && index == boot->next_block - 1) {
        reply(boot, TYPE_PROGRAM_ACK, data, 4);
        break;
      }
      if (event->size != 4 || !boot->receiving || index != boot->next_block || boot->used != VSCP_BOOT_BLOCK_SIZE) {
        reply(boot, TYPE_PROGRAM_NACK, failure, sizeof failure);
        break;
      }
      if (!boot->writing) {
        if (!boot->flash->begin(boot->flash->context)) {
          vscp_boot_resident_abort(boot);
          reply(boot, TYPE_PROGRAM_NACK, failure, sizeof failure);
          break;
        }
        boot->writing = true;
      }
      if (!boot->flash->write(boot->flash->context, boot->next_block * VSCP_BOOT_BLOCK_SIZE, boot->block)) {
        vscp_boot_resident_abort(boot);
        reply(boot, TYPE_PROGRAM_NACK, failure, sizeof failure);
        break;
      }
      boot->sum       = (uint16_t) (boot->sum + vscp_boot_crc16(0xffff, boot->block, VSCP_BOOT_BLOCK_SIZE));
      boot->image_crc = vscp_boot_crc16(boot->image_crc, boot->block, VSCP_BOOT_BLOCK_SIZE);
      ++boot->next_block;
      boot->receiving = false;
      reply(boot, TYPE_PROGRAM_ACK, data, 4);
      break;
    }

    case TYPE_ACTIVATE: {
      const uint16_t expected = activation_crc(boot);
      if (event->size != 2 || boot->receiving || !boot->writing ||
          (uint16_t) (((uint16_t) data[0] << 8) | data[1]) != expected) {
        reply(boot, TYPE_ACTIVATE_NACK, NULL, 0);
        break;
      }
      if (!boot->flash->commit(boot->flash->context, boot->next_block * VSCP_BOOT_BLOCK_SIZE, expected)) {
        vscp_boot_resident_abort(boot);
        reply(boot, TYPE_ACTIVATE_NACK, NULL, 0);
        break;
      }
      boot->writing       = false;
      boot->active        = false;
      boot->reset_pending = true;
      reply(boot, TYPE_ACTIVATE_ACK, NULL, 0);
      return VSCP_BOOT_RESET_AFTER_TX;
    }

    default:
      return VSCP_BOOT_IGNORED;
  }

  boot->last_ms = now_ms;
  return VSCP_BOOT_HANDLED;
}
