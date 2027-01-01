/*
  Protocol tests that every loader in this folder must pass.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef VSCP_BOOT_PROTOCOL_SUITE_H
#define VSCP_BOOT_PROTOCOL_SUITE_H

#include "harness.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  const char *name;
  /* A fresh loader with this activation CRC mode */
  void (*reset)(crc_mode_t mode, target_t *t);
  /* Bytes to upload. Staged loaders are set up for exactly this size. */
  size_t image_size;
  /* A valid image for the target (vectors and so on) */
  void (*make_image)(uint8_t *image, size_t size);
  /* Was this image written (and committed, or handed to the programmer)? */
  bool (*committed)(const uint8_t *image, size_t size);
  /* True if no image was committed since the last reset */
  bool (*nothing_committed)(void);
  /* Make the next flash write / programming call fail; NULL if not possible */
  void (*fail_next)(void);
  /* The reply after the failure: T_PROGRAM_NACK (flash) or T_ACTIVATE_NACK (programmer) */
  uint16_t fail_reply;
  /* Session inactivity timeout in ms */
  uint32_t timeout_ms;
} suite_t;

/* Runs all protocol tests against the loader */
void
run_protocol_suite(const suite_t *s);

#ifdef __cplusplus
}
#endif

#endif
