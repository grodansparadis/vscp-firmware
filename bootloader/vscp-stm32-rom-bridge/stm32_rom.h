#ifndef STM32_ROM_H
#define STM32_ROM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSCP_STM32_BLOCK_SIZE 256u

/* Contiguous flash ranges, in address order. id is the ROM erase index. */
typedef struct {
    uint16_t id;
    uint32_t size;
} stm32_rom_erase_unit_t;

typedef struct {
    uint16_t product_id;
    uint32_t base;
    const stm32_rom_erase_unit_t *units;
    size_t count;
} stm32_rom_profile_t;

typedef struct {
    void *context;
    /* Assert the target's ROM boot straps, reset, wait, and discard stale RX. */
    bool (*enter)(void *context);
    /* Each call transfers exactly size bytes or returns false on failure. */
    bool (*write)(void *context, const uint8_t *data, size_t size, uint32_t timeout_ms);
    bool (*read)(void *context, uint8_t *data, size_t size, uint32_t timeout_ms);
} stm32_rom_io_t;

typedef struct {
    stm32_rom_io_t io;
    const stm32_rom_profile_t *profile;
    uint32_t capacity;
    uint32_t offset;
    uint32_t end_of_unit;
    size_t next_unit;
    uint8_t erase_command;
    bool ready;
} stm32_rom_t;

bool stm32_rom_init(stm32_rom_t *rom, const stm32_rom_io_t *io,
                    const stm32_rom_profile_t *profile);
bool stm32_rom_begin(stm32_rom_t *rom);
bool stm32_rom_write_block(stm32_rom_t *rom, uint32_t offset,
                           const uint8_t data[VSCP_STM32_BLOCK_SIZE]);

#endif
