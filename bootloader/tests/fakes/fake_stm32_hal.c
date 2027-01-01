/*
  Fake STM32F1 HAL flash for host tests. See stm32f1xx_hal.h.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#define _GNU_SOURCE

#include "stm32f1xx_hal.h"

#include <string.h>
#include <sys/mman.h>

fake_scb_t fake_scb;
int fake_flash_fail_erase   = 0;
int fake_flash_fail_program = 0;
int fake_flash_erases       = 0;
bool fake_flash_unlocked    = false;

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

bool
fake_flash_map(void)
{
  void *p = mmap((void *) (uintptr_t) FAKE_FLASH_BASE, FAKE_FLASH_SIZE, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
  if (p != (void *) (uintptr_t) FAKE_FLASH_BASE) {
    if (p != MAP_FAILED) {
      munmap(p, FAKE_FLASH_SIZE);
    }
    return false;
  }
  memset(p, 0xff, FAKE_FLASH_SIZE);
  return true;
}

uint8_t *
fake_flash(void)
{
  return (uint8_t *) (uintptr_t) FAKE_FLASH_BASE;
}

HAL_StatusTypeDef
HAL_FLASH_Unlock(void)
{
  fake_flash_unlocked = true;
  return HAL_OK;
}

HAL_StatusTypeDef
HAL_FLASH_Lock(void)
{
  fake_flash_unlocked = false;
  return HAL_OK;
}

HAL_StatusTypeDef
HAL_FLASH_Program(uint32_t type, uint32_t address, uint64_t data)
{
  if (!fake_flash_unlocked || type != FLASH_TYPEPROGRAM_HALFWORD || (address & 1) || address < FAKE_FLASH_BASE ||
      address + 2 > FAKE_FLASH_BASE + FAKE_FLASH_SIZE) {
    return HAL_ERROR;
  }
  if (fake_flash_fail_program && --fake_flash_fail_program == 0) {
    return HAL_ERROR;
  }
  uint16_t *cell = (uint16_t *) (uintptr_t) address;
  /* STM32F1: a half-word must be erased before it is programmed (0 may be written anytime) */
  if (*cell != 0xffff && (uint16_t) data != 0) {
    return HAL_ERROR;
  }
  *cell = (uint16_t) data;
  return HAL_OK;
}

HAL_StatusTypeDef
HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *erase, uint32_t *page_error)
{
  *page_error = 0xffffffffu;
  if (!fake_flash_unlocked || erase->TypeErase != FLASH_TYPEERASE_PAGES || erase->PageAddress % 1024 ||
      erase->PageAddress < FAKE_FLASH_BASE ||
      erase->PageAddress + erase->NbPages * 1024 > FAKE_FLASH_BASE + FAKE_FLASH_SIZE) {
    return HAL_ERROR;
  }
  if (fake_flash_fail_erase && --fake_flash_fail_erase == 0) {
    *page_error = erase->PageAddress;
    return HAL_ERROR;
  }
  memset((void *) (uintptr_t) erase->PageAddress, 0xff, erase->NbPages * 1024);
  ++fake_flash_erases;
  return HAL_OK;
}
