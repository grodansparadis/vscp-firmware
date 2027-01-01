/*
  VSCP bootloader, algorithm 0x00 (VSCP), for a resident loader

  A portable C99 state machine for a bootloader that lives in the node's
  own flash and programs the application area of the same processor.
  The processor ports (ports/) supply the flash functions and the CAN
  frames. It answers the same CLASS1.PROTOCOL events, with the same
  replies, as the other loaders in this folder; see ../README.md.

  Unlike the other packages it can be started by the application: when
  the application receives ENTER BOOT LOADER (type 12) for itself, it
  stores a boot request with the sender's nickname and resets. The loader
  then calls vscp_boot_resident_start(), which sends the reply (type 13)
  the uploader is waiting for. The VSCP library uploader sends ENTER
  a second time only when the first gets no answer.

  The code uses no 64-bit types, no heap and no recursion, and builds with
  XC8 (PIC18), avr-gcc, arm-none-eabi-gcc and host compilers.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef VSCP_BOOT_RESIDENT_H
#define VSCP_BOOT_RESIDENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Bytes in a VSCP block. The flash port programs one block at a time. */
#ifndef VSCP_BOOT_BLOCK_SIZE
#define VSCP_BOOT_BLOCK_SIZE 256u
#endif

/* A session ends after this many ms without an event from its owner. */
#ifndef VSCP_BOOT_SESSION_TIMEOUT_MS
#define VSCP_BOOT_SESSION_TIMEOUT_MS 30000u
#endif

typedef struct {
  uint16_t vscp_class; /* Only CLASS1.PROTOCOL (0) is handled */
  uint16_t type;
  uint8_t sender; /* Nickname of the sender (the CAN source address) */
  uint8_t size;   /* 0-8 */
  uint8_t data[8];
} vscp_boot_event_t;

typedef enum {
  VSCP_BOOT_SUM_OF_BLOCKS, /* Activation CRC: sum of the block CRCs, modulo 65536 */
  VSCP_BOOT_WHOLE_IMAGE    /* Activation CRC: one CRC-CCITT over the padded image */
} vscp_boot_crc_mode_t;

typedef enum {
  VSCP_BOOT_IGNORED,      /* Not for the loader */
  VSCP_BOOT_HANDLED,      /* Handled; replies were sent */
  VSCP_BOOT_RESET_AFTER_TX /* The new image is committed: reset once the reply is on the bus */
} vscp_boot_action_t;

/* Flash of the application area, supplied by the processor port. */
typedef struct {
  void *context;
  uint32_t capacity; /* Bytes of the application area, a multiple of VSCP_BOOT_BLOCK_SIZE */
  /* Invalidate the committed image. Called once, before the first write. */
  bool (*begin)(void *context);
  /* Erase as needed, program and read back one block at offset (a multiple of the block size). */
  bool (*write)(void *context, uint32_t offset, const uint8_t *block);
  /* Check the image (vectors, CRC) and mark it valid. size: bytes written, crc: the activation CRC. */
  bool (*commit)(void *context, uint32_t size, uint16_t crc);
} vscp_boot_flash_t;

/* For vscp_boot_resident_start(): the uploader's nickname is not known */
#define VSCP_BOOT_OWNER_ANY 0x100u

/* The event is valid only during the call; send it before returning. */
typedef void (*vscp_boot_send_fn)(void *context, const vscp_boot_event_t *event);

typedef struct {
  uint8_t nickname;
  uint8_t guid[16];
  vscp_boot_send_fn send;
  void *send_context;
  const vscp_boot_flash_t *flash;
  vscp_boot_crc_mode_t mode;
  bool active;
  bool writing;
  bool receiving;
  bool reset_pending;
  bool owner_known;
  uint8_t owner;
  uint32_t last_ms;
  uint32_t next_block;
  uint16_t used;
  uint16_t sum;
  uint16_t image_crc;
  uint8_t block[VSCP_BOOT_BLOCK_SIZE];
} vscp_boot_resident_t;

/* CRC-CCITT (polynomial 0x1021, no reflection), as the uploaders compute it. Start with 0xFFFF. */
uint16_t
vscp_boot_crc16(uint16_t crc, const uint8_t *data, size_t size);

/* Returns false for a missing callback or a capacity that is not whole blocks. */
bool
vscp_boot_resident_init(vscp_boot_resident_t *boot,
                        uint8_t nickname,
                        const uint8_t guid[16],
                        vscp_boot_send_fn send,
                        void *send_context,
                        const vscp_boot_flash_t *flash,
                        vscp_boot_crc_mode_t mode);

/*
  Start a session for owner, the nickname of the uploader that sent
  ENTER BOOT LOADER to the application, and send the reply to it.
  With VSCP_BOOT_OWNER_ANY (an application that stores only a boot flag),
  the first node that sends START or CHECK becomes the owner.
*/
void
vscp_boot_resident_start(vscp_boot_resident_t *boot, uint16_t owner, uint32_t now_ms);

/*
  Handle one received event. page is the node's register page select
  value (it is part of ENTER), allow_enter a local decision (a jumper, a
  button, a maintenance mode) to accept ENTER. now_ms is a millisecond
  counter; it may wrap. Call from one task only.
*/
vscp_boot_action_t
vscp_boot_resident_receive(vscp_boot_resident_t *boot,
                           const vscp_boot_event_t *event,
                           uint16_t page,
                           bool allow_enter,
                           uint32_t now_ms);

/* End an inactive session. Call when no event has arrived. */
void
vscp_boot_resident_poll(vscp_boot_resident_t *boot, uint32_t now_ms);

void
vscp_boot_resident_abort(vscp_boot_resident_t *boot);

/*
  For the application: is this event an ENTER BOOT LOADER, algorithm 0,
  for this node? If so, store a boot request with event->sender and reset.
*/
bool
vscp_boot_is_enter_for(const vscp_boot_event_t *event, uint8_t nickname, const uint8_t guid[16], uint16_t page);

#ifdef __cplusplus
}
#endif

#endif
