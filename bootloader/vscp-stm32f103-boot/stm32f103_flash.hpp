#pragma once

#include <cstddef>
#include <cstdint>

namespace vscp {

class Stm32Flash final {
public:
    static constexpr uint32_t app_base = 0x08004000;
    static constexpr uint32_t metadata_base = 0x0800fc00;
    static constexpr uint32_t app_size = metadata_base - app_base;
    static constexpr uint32_t page_size = 1024;

    static bool begin();
    static bool write(uint32_t offset, const uint8_t *data, size_t size);
    static bool commit(uint32_t size);
    static bool application_valid();

    // Call only immediately after reset, before HAL_Init and peripheral setup.
    [[noreturn]] static void jump_to_application();
};

}  // namespace vscp
