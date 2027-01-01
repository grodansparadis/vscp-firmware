/*
  A fake of the parts of the STM32F1 HAL that the STM32F103 loaders use,
  for host tests. Flash is a 64 KiB mapping at the real address
  0x08000000 (fake_flash_map()), with the STM32F1 rules: program only
  erased half-words, only when unlocked, erase whole 1 KiB pages.

  This file is part of VSCP (https://www.vscp.org)
  The MIT License (MIT)
  Copyright (c) 2026-2027 Ake Hedman, the VSCP project <info@vscp.org>
*/

#ifndef FAKE_STM32F1XX_HAL_H
#define FAKE_STM32F1XX_HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifndef STM32F103xB
#define STM32F103xB
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { HAL_OK = 0, HAL_ERROR = 1, HAL_BUSY = 2, HAL_TIMEOUT = 3 } HAL_StatusTypeDef;

typedef struct {
  uint32_t TypeErase;
  uint32_t Banks;
  uint32_t PageAddress;
  uint32_t NbPages;
} FLASH_EraseInitTypeDef;

#define FLASH_TYPEERASE_PAGES      0x00u
#define FLASH_TYPEPROGRAM_HALFWORD 0x01u
#define FLASH_TYPEPROGRAM_WORD     0x02u

HAL_StatusTypeDef HAL_FLASH_Unlock(void);
HAL_StatusTypeDef HAL_FLASH_Lock(void);
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uint32_t address, uint64_t data);
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *erase, uint32_t *page_error);

typedef struct {
  uint32_t VTOR;
} fake_scb_t;
extern fake_scb_t fake_scb;
#define SCB (&fake_scb)
static inline void __DSB(void) {}
static inline void __ISB(void) {}

/* The branch to the application; the test longjmps out of it */
#if defined(__cplusplus)
[[noreturn]]
#else
_Noreturn
#endif
void vscp_stm32_host_branch(uint32_t stack, uint32_t reset);

/* ---- For the tests ---- */
#define FAKE_FLASH_BASE 0x08000000u
#define FAKE_FLASH_SIZE (64u * 1024u)
/* Maps the flash; false if the address range is not free in this process */
bool fake_flash_map(void);
uint8_t *fake_flash(void);
extern int fake_flash_fail_erase;   /* fail the n:th erase from now */
extern int fake_flash_fail_program; /* fail the n:th program from now */
extern int fake_flash_erases;
extern bool fake_flash_unlocked;

#ifdef __cplusplus
}
#endif

#endif
