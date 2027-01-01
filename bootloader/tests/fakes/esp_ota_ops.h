/*
  A fake of the ESP-IDF OTA API (esp_ota_ops.h) for host tests of
  vscp-esp32-ota. Two OTA slots; esp_ota_end() checks the image magic
  byte 0xE9 like ESP-IDF's image check does first.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef FAKE_ESP_OTA_OPS_H
#define FAKE_ESP_OTA_OPS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int esp_err_t;
#define ESP_OK                     0
#define ESP_FAIL                   -1
#define ESP_ERR_OTA_VALIDATE_FAILED 0x1503

typedef uint32_t esp_ota_handle_t;
#define OTA_SIZE_UNKNOWN           0xffffffffu
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffeu

typedef struct {
  uint32_t address;
  uint32_t size;
  const char *label;
} esp_partition_t;

const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start_from);
const esp_partition_t *esp_ota_get_boot_partition(void);
const esp_partition_t *esp_ota_get_running_partition(void);
esp_err_t esp_ota_begin(const esp_partition_t *partition, size_t image_size, esp_ota_handle_t *out_handle);
esp_err_t esp_ota_write(esp_ota_handle_t handle, const void *data, size_t size);
esp_err_t esp_ota_end(esp_ota_handle_t handle);
esp_err_t esp_ota_abort(esp_ota_handle_t handle);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition);

/* ---- For the tests ---- */
typedef struct {
  esp_partition_t slots[2];
  int running;          /* index of the running and boot slot */
  int boot;
  uint8_t data[2][65536];
  size_t written;       /* bytes written in the open session */
  int open;             /* 1 while a handle is open */
  int aborts;
  int fail_write;       /* fail the n:th write from now */
  int no_update_slot;   /* esp_ota_get_next_update_partition() returns NULL */
} fake_ota_t;
extern fake_ota_t fake_ota;
void fake_ota_reset(void);

#ifdef __cplusplus
}
#endif

#endif
