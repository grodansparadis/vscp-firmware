/*
  Fake ESP-IDF OTA API for host tests. See esp_ota_ops.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#include "esp_ota_ops.h"

#include <string.h>

fake_ota_t fake_ota;

void
fake_ota_reset(void)
{
  memset(&fake_ota, 0, sizeof fake_ota);
  fake_ota.slots[0] = (esp_partition_t){ 0x10000, 65536, "ota_0" };
  fake_ota.slots[1] = (esp_partition_t){ 0x20000, 65536, "ota_1" };
  memset(fake_ota.data, 0xff, sizeof fake_ota.data);
}

static int
other(void)
{
  return fake_ota.running ? 0 : 1;
}

const esp_partition_t *
esp_ota_get_next_update_partition(const esp_partition_t *start_from)
{
  (void) start_from;
  return fake_ota.no_update_slot ? NULL : &fake_ota.slots[other()];
}

const esp_partition_t *
esp_ota_get_boot_partition(void)
{
  return &fake_ota.slots[fake_ota.boot];
}

const esp_partition_t *
esp_ota_get_running_partition(void)
{
  return &fake_ota.slots[fake_ota.running];
}

esp_err_t
esp_ota_begin(const esp_partition_t *partition, size_t image_size, esp_ota_handle_t *out_handle)
{
  if (fake_ota.open || partition != &fake_ota.slots[other()] || image_size != OTA_WITH_SEQUENTIAL_WRITES) {
    return ESP_FAIL;
  }
  memset(fake_ota.data[other()], 0xff, sizeof fake_ota.data[0]);
  fake_ota.written = 0;
  fake_ota.open    = 1;
  *out_handle      = 7;
  return ESP_OK;
}

esp_err_t
esp_ota_write(esp_ota_handle_t handle, const void *data, size_t size)
{
  if (!fake_ota.open || handle != 7 || fake_ota.written + size > sizeof fake_ota.data[0]) {
    return ESP_FAIL;
  }
  if (fake_ota.fail_write && --fake_ota.fail_write == 0) {
    return ESP_FAIL;
  }
  memcpy(fake_ota.data[other()] + fake_ota.written, data, size);
  fake_ota.written += size;
  return ESP_OK;
}

esp_err_t
esp_ota_end(esp_ota_handle_t handle)
{
  if (!fake_ota.open || handle != 7) {
    return ESP_FAIL;
  }
  fake_ota.open = 0;
  return fake_ota.written && fake_ota.data[other()][0] == 0xe9 ? ESP_OK : ESP_ERR_OTA_VALIDATE_FAILED;
}

esp_err_t
esp_ota_abort(esp_ota_handle_t handle)
{
  (void) handle;
  fake_ota.open = 0;
  ++fake_ota.aborts;
  return ESP_OK;
}

esp_err_t
esp_ota_set_boot_partition(const esp_partition_t *partition)
{
  if (partition != &fake_ota.slots[other()]) {
    return ESP_FAIL;
  }
  fake_ota.boot = other();
  return ESP_OK;
}
