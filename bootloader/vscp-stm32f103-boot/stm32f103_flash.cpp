#include "stm32f103_flash.hpp"
#include "stm32f1xx_hal.h"

#if !defined(STM32F103xB)
#error "This flash layout is for the STM32F103C8/CB HAL device family"
#endif

namespace vscp {
namespace {
constexpr uint16_t committed = 0xa53c;

uint16_t read16(uint32_t address)
{
    return *reinterpret_cast<const volatile uint16_t *>(address);
}

uint32_t read32(uint32_t address)
{
    return *reinterpret_cast<const volatile uint32_t *>(address);
}

bool erase_page(uint32_t address)
{
    FLASH_EraseInitTypeDef erase{};
    erase.TypeErase = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = address;
    erase.NbPages = 1;
    uint32_t error;
    return HAL_FLASHEx_Erase(&erase, &error) == HAL_OK;
}

bool program16(uint32_t address, uint16_t value)
{
    if (value != 0xffff &&
        HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, address, value) != HAL_OK) {
        return false;
    }
    return read16(address) == value;
}

bool program32(uint32_t address, uint32_t value)
{
    return program16(address, static_cast<uint16_t>(value)) &&
           program16(address + 2, static_cast<uint16_t>(value >> 16));
}

class FlashAccess {
public:
    const bool ready = HAL_FLASH_Unlock() == HAL_OK;
    ~FlashAccess() { HAL_FLASH_Lock(); }
};

bool valid_vectors(uint32_t size)
{
    if (size < 8 || size > Stm32Flash::app_size) {
        return false;
    }
    const uint32_t stack = read32(Stm32Flash::app_base);
    const uint32_t reset = read32(Stm32Flash::app_base + 4);
    const uint32_t entry = reset & ~uint32_t{1};
    return stack > 0x20000000 && stack <= 0x20005000 && !(stack & 7) &&
           (reset & 1) && entry >= Stm32Flash::app_base + 8 &&
           entry < Stm32Flash::app_base + size;
}

uint32_t image_crc(uint32_t size)
{
    const auto *data = reinterpret_cast<const volatile uint8_t *>(Stm32Flash::app_base);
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
// Host tests (../tests): the fake HAL supplies the branch
[[noreturn]] void branch_to_reset(uint32_t stack, uint32_t reset)
{
    vscp_stm32_host_branch(stack, reset);
}
#else
[[gnu::naked, noreturn]] void branch_to_reset(uint32_t, uint32_t)
{
    __asm volatile("msr msp, r0\n"
                   "bx r1\n");
}
#endif
}  // namespace

bool Stm32Flash::begin()
{
    const FlashAccess flash;
    // Invalidate the previous image before any application page changes.
    return flash.ready && erase_page(metadata_base) && read16(metadata_base + 8) == 0xffff;
}

bool Stm32Flash::write(uint32_t offset, const uint8_t *data, size_t size)
{
    constexpr uint32_t block_size = 256;
    if (size != block_size || offset % block_size || offset > app_size - block_size) {
        return false;
    }
    const FlashAccess flash;
    const uint32_t address = app_base + offset;
    if (!flash.ready || (offset % page_size == 0 && !erase_page(address))) {
        return false;
    }
    for (size_t i = 0; i < size; i += 2) {
        const uint16_t value = data[i] | (uint16_t{data[i + 1]} << 8);
        if (!program16(address + i, value)) {
            return false;
        }
    }
    return true;
}

bool Stm32Flash::commit(uint32_t size)
{
    if (!valid_vectors(size)) {
        return false;
    }
    const uint32_t crc = image_crc(size);
    const FlashAccess flash;
    return flash.ready && program32(metadata_base, size) &&
           program32(metadata_base + 4, crc) &&
           program16(metadata_base + 8, committed);
}

bool Stm32Flash::application_valid()
{
    if (read16(metadata_base + 8) != committed) {
        return false;
    }
    const uint32_t size = read32(metadata_base);
    return valid_vectors(size) && image_crc(size) == read32(metadata_base + 4);
}

[[noreturn]] void Stm32Flash::jump_to_application()
{
    const uint32_t stack = read32(app_base);
    const uint32_t reset = read32(app_base + 4);
    SCB->VTOR = app_base;
    __DSB();
    __ISB();
    branch_to_reset(stack, reset);
}
}  // namespace vscp
