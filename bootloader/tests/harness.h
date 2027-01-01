/*
  Test harness for the VSCP bootloaders in this folder.

  Every loader here uses the same event layout, so the tests drive all of
  them through one generic event type and one simulated uploader. The
  uploader follows the sequence of the VSCP library's CBootDevice_VSCP
  (the code VSCP Works uses): ENTER (8 bytes), then per block START with
  6 bytes, 8-byte DATA chunks each answered with CHUNK ACK, BLOCK DATA ACK
  with the block CRC after the last chunk, PROGRAM, and at the end
  ACTIVATE with the activation CRC (CBootDevice_VSCP does not send it yet).

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef VSCP_BOOT_TEST_HARNESS_H
#define VSCP_BOOT_TEST_HARNESS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Same layout as the event type of every loader in this folder */
typedef struct {
  uint16_t vscp_class;
  uint16_t type;
  uint8_t sender;
  uint8_t size;
  uint8_t data[8];
} ev_t;

enum {
  T_ENTER         = 12,
  T_BOOT_ACK      = 13,
  T_BOOT_NACK     = 14,
  T_START         = 15,
  T_DATA          = 16,
  T_BLOCK_ACK     = 17,
  T_PROGRAM       = 19,
  T_PROGRAM_ACK   = 20,
  T_PROGRAM_NACK  = 21,
  T_ACTIVATE      = 22,
  T_ACTIVATE_ACK  = 48,
  T_ACTIVATE_NACK = 49,
  T_START_ACK     = 50,
  T_START_NACK    = 51,
  T_CHUNK_ACK     = 52,
  T_CHUNK_NACK    = 53,
  T_CHECK         = 54,
  T_ABORT         = 55,
  T_ABORT_ACK     = 56
};

#define NODE_NICKNAME 0x2a
#define HOST_NICKNAME 0x01
#define NODE_PAGE     0x0102

extern const uint8_t node_guid[16];

/* ---- Checks ---- */

extern int harness_failures;
extern int harness_checks;

#define CHECK(cond)                                                                                                    \
  do {                                                                                                                 \
    ++harness_checks;                                                                                                  \
    if (!(cond)) {                                                                                                     \
      ++harness_failures;                                                                                              \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);                                         \
    }                                                                                                                  \
  } while (0)

#define CHECK_EQ(a, b)                                                                                                 \
  do {                                                                                                                 \
    long long a_ = (long long) (a), b_ = (long long) (b);                                                              \
    ++harness_checks;                                                                                                  \
    if (a_ != b_) {                                                                                                    \
      ++harness_failures;                                                                                              \
      fprintf(stderr, "%s:%d: CHECK_EQ failed: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, #b, a_, b_);        \
    }                                                                                                                  \
  } while (0)

typedef void (*test_fn)(void);
#define RUN(test)                                                                                                      \
  do {                                                                                                                 \
    int before_ = harness_failures;                                                                                    \
    test();                                                                                                            \
    printf("%s %s\n", harness_failures == before_ ? "PASS" : "FAIL", #test);                                           \
  } while (0)

/* Prints a summary and returns the exit code for main() */
int
harness_result(const char *suite);

/* ---- Replies sent by a loader ---- */

#define REPLY_MAX 64
extern ev_t replies[REPLY_MAX];
extern int reply_count;
extern int reply_total;

/* Send callback for every loader: copies the event into replies[] */
void
harness_send(void *context, const void *event);
void
replies_clear(void);
/* The last reply, or NULL */
const ev_t *
reply_last(void);
/* Number of replies of this type since the last clear */
int
replies_of(uint16_t type);

/* ---- The target under test ---- */

typedef struct {
  void *boot;
  /* Calls the loader's receive function and returns its action as an int */
  int (*receive)(void *boot, const ev_t *event, uint16_t page, bool allow_enter, uint64_t now_ms);
  void (*poll)(void *boot, uint64_t now_ms);
  /* The action value the loader returns after a committed ACTIVATE (0 if none) */
  int after_activate;
} target_t;

/* Build and deliver one event from the host; returns the action */
int
host_send(const target_t *t, uint8_t sender, uint16_t type, const uint8_t *data, uint8_t size, uint64_t now_ms);

/* ENTER for this node: [nickname, algorithm, GUID0, GUID3, GUID5, GUID7, page MSB, page LSB] */
void
make_enter(uint8_t out[8], uint8_t nickname, uint8_t algorithm, uint16_t page);

/* ---- The simulated uploader ---- */

typedef enum { CRC_SUM_OF_BLOCKS, CRC_WHOLE_IMAGE } crc_mode_t;

typedef struct {
  crc_mode_t mode;
  uint8_t chunk;        /* DATA chunk size, 8 for Level I like CBootDevice_VSCP */
  bool send_activate;   /* CBootDevice_VSCP stops after the last PROGRAM */
  bool skip_enter;      /* For a resident loader that was started by the application */
  int drop_program_ack; /* Lose the first PROGRAM ACK of this block (-1: never) */
  uint64_t now_ms;      /* Clock for the events; advanced by 1 ms per event */
} upload_opts_t;

typedef struct {
  bool ok;
  const char *error; /* Where it failed */
  uint32_t block_size;
  uint32_t block_count;
  uint32_t blocks_sent;
  int last_action;
  uint16_t activation_crc;
} upload_result_t;

upload_opts_t
upload_defaults(void);

/* CRC-CCITT, polynomial 0x1021, init 0xFFFF, no reflection (crcFast in the VSCP library) */
uint16_t
crc_ccitt(uint16_t crc, const uint8_t *data, size_t size);

/* Uploads image (padded with 0xFF to whole blocks) to the target */
upload_result_t
upload(const target_t *t, const uint8_t *image, size_t size, const upload_opts_t *opts);

/* Fills buf with a deterministic pattern */
void
fill_pattern(uint8_t *buf, size_t size, uint32_t seed);

#ifdef __cplusplus
}
#endif

#endif
