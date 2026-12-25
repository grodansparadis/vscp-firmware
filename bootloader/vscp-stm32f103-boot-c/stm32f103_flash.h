#ifndef VSCP_STM32F103_FLASH_H
#define VSCP_STM32F103_FLASH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSCP_STM32_APP_BASE UINT32_C(0x08004000)
#define VSCP_STM32_METADATA_BASE UINT32_C(0x0800fc00)
#define VSCP_STM32_APP_SIZE (VSCP_STM32_METADATA_BASE - VSCP_STM32_APP_BASE)
#define VSCP_STM32_FLASH_PAGE_SIZE 1024u
#define VSCP_STM32_BLOCK_SIZE 256u

bool vscp_stm32_flash_begin(void);
bool vscp_stm32_flash_write(uint32_t offset, const uint8_t *data, size_t size);
bool vscp_stm32_flash_commit(uint32_t size);
bool vscp_stm32_application_valid(void);

/* Call before HAL_Init(), after checking vscp_stm32_application_valid(). */
_Noreturn void vscp_stm32_jump_to_application(void);

#endif
