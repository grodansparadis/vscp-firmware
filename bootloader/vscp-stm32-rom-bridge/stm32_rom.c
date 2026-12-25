#include "stm32_rom.h"

#include <string.h>

enum { ACK = 0x79, GET = 0x00, GET_ID = 0x02, READ = 0x11,
       WRITE = 0x31, ERASE = 0x43, EXTENDED_ERASE = 0x44,
       IO_TIMEOUT = 1000, ERASE_TIMEOUT = 30000 };

static bool tx(stm32_rom_t *rom, const uint8_t *data, size_t size)
{
    return rom->io.write(rom->io.context, data, size, IO_TIMEOUT);
}

static bool rx(stm32_rom_t *rom, uint8_t *data, size_t size, uint32_t timeout)
{
    return rom->io.read(rom->io.context, data, size, timeout);
}

static bool ack(stm32_rom_t *rom, uint32_t timeout)
{
    uint8_t value;
    return rx(rom, &value, 1, timeout) && value == ACK;
}

static bool command(stm32_rom_t *rom, uint8_t code)
{
    const uint8_t bytes[] = {code, (uint8_t)~code};
    return tx(rom, bytes, sizeof bytes) && ack(rom, IO_TIMEOUT);
}

static bool packet(stm32_rom_t *rom, uint8_t *buffer, size_t size, uint32_t timeout)
{
    uint8_t xor = 0;
    for (size_t i = 0; i < size; ++i) {
        xor ^= buffer[i];
    }
    buffer[size] = xor;
    return tx(rom, buffer, size + 1) && ack(rom, timeout);
}

static bool address(stm32_rom_t *rom, uint32_t value)
{
    uint8_t bytes[5] = {(uint8_t)(value >> 24), (uint8_t)(value >> 16),
                        (uint8_t)(value >> 8), (uint8_t)value};
    return packet(rom, bytes, 4, IO_TIMEOUT);
}

bool stm32_rom_init(stm32_rom_t *rom, const stm32_rom_io_t *io,
                    const stm32_rom_profile_t *profile)
{
    if (!rom) {
        return false;
    }
    *rom = (stm32_rom_t){0};
    if (!io || !io->enter || !io->read || !io->write || !profile ||
        !profile->units || !profile->count || profile->base < 0x08000000u ||
        profile->base >= 0x09000000u || profile->base % VSCP_STM32_BLOCK_SIZE) {
        return false;
    }
    uint32_t capacity = 0;
    for (size_t i = 0; i < profile->count; ++i) {
        const stm32_rom_erase_unit_t unit = profile->units[i];
        if (!unit.size || unit.size % VSCP_STM32_BLOCK_SIZE ||
            unit.size > 0x09000000u - profile->base - capacity ||
            unit.id >= 0xfff0 || (i && unit.id <= profile->units[i - 1].id)) {
            return false;
        }
        capacity += unit.size;
    }
    rom->profile = profile;
    rom->io = *io;
    rom->capacity = capacity;
    return true;
}

bool stm32_rom_begin(stm32_rom_t *rom)
{
    rom->ready = false;
    const uint8_t sync = 0x7f;
    uint8_t count, response[256];
    if (!rom->profile || !rom->io.enter(rom->io.context) ||
        !tx(rom, &sync, 1) || !ack(rom, IO_TIMEOUT) ||
        !command(rom, GET) || !rx(rom, &count, 1, IO_TIMEOUT) ||
        !rx(rom, response, (size_t)count + 1, IO_TIMEOUT) || !ack(rom, IO_TIMEOUT)) {
        return false;
    }
    const bool read_supported = memchr(response + 1, READ, count) != NULL;
    const bool write_supported = memchr(response + 1, WRITE, count) != NULL;
    const bool extended = memchr(response + 1, EXTENDED_ERASE, count) != NULL;
    const bool legacy = memchr(response + 1, ERASE, count) != NULL;
    const uint16_t last_id = rom->profile->units[rom->profile->count - 1].id;
    if (!read_supported || !write_supported || (!extended && (!legacy || last_id > 255)) ||
        !command(rom, GET_ID) || !rx(rom, &count, 1, IO_TIMEOUT) || count != 1 ||
        !rx(rom, response, 2, IO_TIMEOUT) || !ack(rom, IO_TIMEOUT) ||
        (((uint16_t)response[0] << 8) | response[1]) != rom->profile->product_id) {
        return false;
    }
    rom->erase_command = extended ? EXTENDED_ERASE : ERASE;
    rom->offset = 0;
    rom->end_of_unit = 0;
    rom->next_unit = 0;
    rom->ready = true;
    return true;
}

static bool erase(stm32_rom_t *rom, uint16_t id)
{
    if (!command(rom, rom->erase_command)) {
        return false;
    }
    if (rom->erase_command == EXTENDED_ERASE) {
        uint8_t bytes[5] = {0, 0, (uint8_t)(id >> 8), (uint8_t)id};
        return packet(rom, bytes, 4, ERASE_TIMEOUT);
    }
    uint8_t bytes[3] = {0, (uint8_t)id};
    return packet(rom, bytes, 2, ERASE_TIMEOUT);
}

bool stm32_rom_write_block(stm32_rom_t *rom, uint32_t offset,
                           const uint8_t data[VSCP_STM32_BLOCK_SIZE])
{
    if (!rom->ready || offset != rom->offset || offset >= rom->capacity) {
        return false;
    }
    rom->ready = false;
    if (offset == rom->end_of_unit) {
        const stm32_rom_erase_unit_t unit = rom->profile->units[rom->next_unit];
        if (!erase(rom, unit.id)) {
            return false;
        }
        ++rom->next_unit;
        rom->end_of_unit += unit.size;
    }
    const uint32_t target = rom->profile->base + offset;
    uint8_t buffer[VSCP_STM32_BLOCK_SIZE + 2] = {VSCP_STM32_BLOCK_SIZE - 1};
    const uint8_t read_length[] = {VSCP_STM32_BLOCK_SIZE - 1, 0};
    memcpy(buffer + 1, data, VSCP_STM32_BLOCK_SIZE);
    if (!command(rom, WRITE) || !address(rom, target) ||
        !packet(rom, buffer, VSCP_STM32_BLOCK_SIZE + 1, IO_TIMEOUT) ||
        !command(rom, READ) || !address(rom, target) ||
        !tx(rom, read_length, sizeof read_length) || !ack(rom, IO_TIMEOUT) ||
        !rx(rom, buffer, VSCP_STM32_BLOCK_SIZE, IO_TIMEOUT) ||
        memcmp(buffer, data, VSCP_STM32_BLOCK_SIZE) != 0) {
        return false;
    }
    rom->offset += VSCP_STM32_BLOCK_SIZE;
    rom->ready = true;
    return true;
}
