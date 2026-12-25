#include "kinetis_uart.h"
#include <string.h>

enum {
    START = 0x5a, ACK = 0xa1, COMMAND = 0xa4, DATA = 0xa5,
    PING = 0xa6, PING_RESPONSE = 0xa7,
    ERASE_REGION = 2, READ_MEMORY = 3, WRITE_MEMORY = 4, GET_PROPERTY = 7,
    GENERIC_RESPONSE = 0xa0, READ_RESPONSE = 0xa3, PROPERTY_RESPONSE = 0xa7,
    FLASH_START = 3, FLASH_SIZE = 4, FLASH_SECTOR_SIZE = 5, AVAILABLE_COMMANDS = 7, MAX_PACKET = 0x0b,
    PACKET_CAPACITY = 256, FLASH_CONFIG = 0x400, FLASH_CONFIG_END = 0x410,
    TIMEOUT = 1000, ERASE_TIMEOUT = 30000
};

static uint16_t crc16(uint16_t crc, const uint8_t *bytes, size_t size)
{
    while (size--) {
        crc ^= (uint16_t)*bytes++ << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
    }
    return crc;
}

static uint16_t le16(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void store32(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(value >> (8 * i));
    }
}

static bool send_packet(const kinetis_uart_t *uart, uint8_t type,
                        const uint8_t *data, size_t size)
{
    uint8_t frame[6 + PACKET_CAPACITY] = {START, type, (uint8_t)size, (uint8_t)(size >> 8)};
    const uint16_t crc = crc16(crc16(0, frame, 4), data, size);
    frame[4] = (uint8_t)crc;
    frame[5] = (uint8_t)(crc >> 8);
    memcpy(frame + 6, data, size);
    uint8_t response[2];
    return uart->write(uart->context, frame, size + 6, TIMEOUT) &&
           uart->read(uart->context, response, sizeof response, TIMEOUT) &&
           response[0] == START && response[1] == ACK;
}

static bool receive_packet(const kinetis_uart_t *uart, uint8_t type,
                           uint8_t *data, size_t limit, size_t *size, uint32_t timeout)
{
    uint8_t header[6];
    const uint8_t ack[] = {START, ACK};
    if (!uart->read(uart->context, header, 2, timeout) || header[0] != START ||
        header[1] != type || !uart->read(uart->context, header + 2, 4, TIMEOUT)) {
        return false;
    }
    *size = le16(header + 2);
    return *size && *size <= limit &&
           uart->read(uart->context, data, *size, TIMEOUT) &&
           le16(header + 4) == crc16(crc16(0, header, 4), data, *size) &&
           uart->write(uart->context, ack, sizeof ack, TIMEOUT);
}

static bool command(const kinetis_uart_t *uart, uint8_t tag, uint8_t flags,
                    uint32_t first, uint32_t second)
{
    uint8_t params[12] = {tag, flags, 0, 2};
    store32(params + 4, first);
    store32(params + 8, second);
    return send_packet(uart, COMMAND, params, sizeof params);
}

static bool response(const kinetis_uart_t *uart, uint8_t tag, uint8_t flags,
                     uint32_t *value, uint32_t timeout)
{
    uint8_t data[12];
    size_t size;
    if (!receive_packet(uart, COMMAND, data, sizeof data, &size, timeout) ||
        size != sizeof data || data[0] != tag || data[1] != flags ||
        data[3] != 2 || le32(data + 4) != 0) {
        return false;
    }
    *value = le32(data + 8);
    return true;
}

static bool generic(const kinetis_uart_t *uart, uint8_t tag, uint32_t timeout)
{
    uint32_t value;
    return response(uart, GENERIC_RESPONSE, 0, &value, timeout) && value == tag;
}

static bool property(const kinetis_uart_t *uart, uint32_t tag, uint32_t *value)
{
    uint8_t params[8] = {GET_PROPERTY, 0, 0, 1};
    store32(params + 4, tag);
    return send_packet(uart, COMMAND, params, sizeof params) &&
           response(uart, PROPERTY_RESPONSE, 0, value, TIMEOUT);
}

static bool program(const kinetis_uart_t *uart, uint32_t address,
                    const uint8_t *image, uint32_t size, size_t max_packet)
{
    if (!command(uart, WRITE_MEMORY, 1, address, size) ||
        !generic(uart, WRITE_MEMORY, TIMEOUT)) {
        return false;
    }
    for (size_t offset = 0; offset < size;) {
        const size_t count = size - offset < max_packet ? size - offset : max_packet;
        if (!send_packet(uart, DATA, image + offset, count)) {
            return false;
        }
        offset += count;
    }
    return generic(uart, WRITE_MEMORY, TIMEOUT);
}

static bool verify(const kinetis_uart_t *uart, uint32_t address,
                   const uint8_t *image, uint32_t size)
{
    uint32_t reported;
    if (!command(uart, READ_MEMORY, 0, address, size) ||
        !response(uart, READ_RESPONSE, 1, &reported, TIMEOUT) || reported != size) {
        return false;
    }
    bool matches = true;
    for (size_t offset = 0; offset < size;) {
        uint8_t data[PACKET_CAPACITY];
        size_t count;
        const size_t limit = size - offset < sizeof data ? size - offset : sizeof data;
        if (!receive_packet(uart, DATA, data, limit, &count, TIMEOUT)) {
            return false;
        }
        matches = matches && memcmp(data, image + offset, count) == 0;
        offset += count;
    }
    return generic(uart, READ_MEMORY, TIMEOUT) && matches;
}

bool kinetis_upload(const kinetis_uart_t *uart, const uint8_t *image, size_t size)
{
    if (!uart || !uart->enter || !uart->read || !uart->write || !image ||
        size < FLASH_CONFIG_END || size > UINT32_MAX || size % 4 ||
        image[FLASH_CONFIG + 12] != 0xfe ||
        !(le32(image + 4) & 1) || le32(image + 4) >= size) {
        return false;
    }

    const uint8_t ping[] = {START, PING};
    uint8_t pong[10];
    uint32_t base, capacity, sector, max_packet, commands;
    if (!uart->enter(uart->context) ||
        !uart->write(uart->context, ping, sizeof ping, TIMEOUT) ||
        !uart->read(uart->context, pong, sizeof pong, TIMEOUT) ||
        pong[0] != START || pong[1] != PING_RESPONSE || pong[5] != 'P' ||
        le16(pong + 8) != crc16(0, pong, 8) ||
        !property(uart, FLASH_START, &base) || base != 0 ||
        !property(uart, FLASH_SIZE, &capacity) || size > capacity ||
        !property(uart, FLASH_SECTOR_SIZE, &sector) || !sector ||
        sector % 4 || capacity % sector ||
        !property(uart, AVAILABLE_COMMANDS, &commands) || (commands & 0x0e) != 0x0e ||
        !property(uart, MAX_PACKET, &max_packet) || max_packet < 4 ||
        !verify(uart, FLASH_CONFIG, image + FLASH_CONFIG, FLASH_CONFIG_END - FLASH_CONFIG)) {
        return false;
    }
    if (max_packet > PACKET_CAPACITY) {
        max_packet = PACKET_CAPACITY;
    }
    max_packet &= ~UINT32_C(3);

    for (uint32_t offset = 0; offset < size;) {
        const uint32_t count = size - offset < sector ? (uint32_t)(size - offset) : sector;
        if (!command(uart, ERASE_REGION, 0, offset, sector) ||
            !generic(uart, ERASE_REGION, ERASE_TIMEOUT) ||
            !program(uart, offset, image + offset, count, max_packet) ||
            !verify(uart, offset, image + offset, count)) {
            return false;
        }
        offset += count;
    }
    return true;
}
