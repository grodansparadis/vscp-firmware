#include "stm32f103_flash.h"
#include "stm32f1xx_hal.h"

#if !defined(STM32F103xB)
#error "This flash layout is for the STM32F103C8/CB HAL device family"
#endif

static const uint16_t committed = 0xa53c;

static uint16_t read16(uint32_t address)
{
    return *(const volatile uint16_t *)(uintptr_t)address;
}

static uint32_t read32(uint32_t address)
{
    return *(const volatile uint32_t *)(uintptr_t)address;
}

static bool erase_page(uint32_t address)
{
    FLASH_EraseInitTypeDef erase = {0};
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = address;
    erase.NbPages = 1;
    uint32_t error;
    return HAL_FLASHEx_Erase(&erase, &error) == HAL_OK;
}

static bool program16(uint32_t address, uint16_t value)
{
    if (value != 0xffff &&
        HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, address, value) != HAL_OK) {
        return false;
    }
    return read16(address) == value;
}

static bool program32(uint32_t address, uint32_t value)
{
    return program16(address, (uint16_t)(value)) &&
           program16(address + 2, (uint16_t)(value >> 16));
}

static bool valid_vectors(uint32_t size)
{
    if (size < 8 || size > VSCP_STM32_APP_SIZE) {
        return false;
    }
    const uint32_t stack = read32(VSCP_STM32_APP_BASE);
    const uint32_t reset = read32(VSCP_STM32_APP_BASE + 4);
    const uint32_t entry = reset & ~UINT32_C(1);
    return stack > 0x20000000 && stack <= 0x20005000 && !(stack & 7) &&
           (reset & 1) && entry >= VSCP_STM32_APP_BASE + 8 &&
           entry < VSCP_STM32_APP_BASE + size;
}

static uint32_t image_crc(uint32_t size)
{
    const volatile uint8_t *data = (const volatile uint8_t *)(uintptr_t)VSCP_STM32_APP_BASE;
    uint32_t crc = 0xffffffff;
    for (uint32_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
        }
    }
    return ~crc;
}

#if defined(VSCP_STM32_HOST_TEST)
/* Host tests (../tests): the fake HAL supplies the branch */
#define branch_to_reset vscp_stm32_host_branch
#else
__attribute__((naked, noreturn)) static void branch_to_reset(
    uint32_t stack __attribute__((unused)), uint32_t reset __attribute__((unused)))
{
    __asm__("msr msp, r0\n"
            "bx r1\n");
}
#endif

bool vscp_stm32_flash_begin(void)
{
    /* Invalidate the previous image before any application page changes. */
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return false;
    }
    const bool ok = erase_page(VSCP_STM32_METADATA_BASE) &&
                    read16(VSCP_STM32_METADATA_BASE + 8) == 0xffff;
    HAL_FLASH_Lock();
    return ok;
}

bool vscp_stm32_flash_write(uint32_t offset, const uint8_t *data, size_t size)
{
    if (size != VSCP_STM32_BLOCK_SIZE || offset % VSCP_STM32_BLOCK_SIZE ||
        offset > VSCP_STM32_APP_SIZE - VSCP_STM32_BLOCK_SIZE) {
        return false;
    }
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return false;
    }
    const uint32_t address = VSCP_STM32_APP_BASE + offset;
    bool ok = offset % VSCP_STM32_FLASH_PAGE_SIZE != 0 || erase_page(address);
    for (size_t i = 0; ok && i < size; i += 2) {
        const uint16_t value = data[i] | ((uint16_t)data[i + 1] << 8);
        ok = program16(address + i, value);
    }
    HAL_FLASH_Lock();
    return ok;
}

bool vscp_stm32_flash_commit(uint32_t size)
{
    if (!valid_vectors(size)) {
        return false;
    }
    const uint32_t crc = image_crc(size);
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return false;
    }
    const bool ok = program32(VSCP_STM32_METADATA_BASE, size) &&
                    program32(VSCP_STM32_METADATA_BASE + 4, crc) &&
                    program16(VSCP_STM32_METADATA_BASE + 8, committed);
    HAL_FLASH_Lock();
    return ok;
}

bool vscp_stm32_application_valid(void)
{
    if (read16(VSCP_STM32_METADATA_BASE + 8) != committed) {
        return false;
    }
    const uint32_t size = read32(VSCP_STM32_METADATA_BASE);
    return valid_vectors(size) && image_crc(size) == read32(VSCP_STM32_METADATA_BASE + 4);
}

_Noreturn void vscp_stm32_jump_to_application(void)
{
    const uint32_t stack = read32(VSCP_STM32_APP_BASE);
    const uint32_t reset = read32(VSCP_STM32_APP_BASE + 4);
    SCB->VTOR = VSCP_STM32_APP_BASE;
    __DSB();
    __ISB();
    branch_to_reset(stack, reset);
}
