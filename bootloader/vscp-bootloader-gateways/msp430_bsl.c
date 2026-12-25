#include "backends.h"
#include <string.h>

enum {
    BASE = 0x4400, LIMIT = 0x14000, SIGNATURES = 0xff80,
    VECTORS = 0xff90, RESET_VECTOR = 0xfffe, CHUNK = 64, TIMEOUT = 2000
};

static uint16_t crc16(const uint8_t *data, size_t size)
{
    uint16_t crc = 0xffff;
    while (size--) {
        crc ^= (uint16_t)*data++ << 8;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
    }
    return crc;
}

static bool exchange(const vscp_msp430_config_t *cfg, const uint8_t *command,
                     size_t length, uint8_t *reply, size_t reply_size)
{
    uint8_t frame[CHUNK + 9] = {0x80, (uint8_t)length, 0};
    memcpy(frame + 3, command, length);
    const uint16_t crc = crc16(command, length);
    frame[length + 3] = (uint8_t)crc;
    frame[length + 4] = (uint8_t)(crc >> 8);
    uint8_t header[4], checksum[2];
    return cfg->write(cfg->board, frame, length + 5, TIMEOUT) &&
           cfg->read(cfg->board, header, 1, TIMEOUT) && header[0] == 0 &&
           cfg->read(cfg->board, header + 1, 3, TIMEOUT) &&
           header[1] == 0x80 && header[2] == reply_size && header[3] == 0 &&
           cfg->read(cfg->board, reply, reply_size, TIMEOUT) &&
           cfg->read(cfg->board, checksum, sizeof checksum, TIMEOUT) &&
           crc16(reply, reply_size) == (checksum[0] | ((uint16_t)checksum[1] << 8));
}

static bool status(const vscp_msp430_config_t *cfg, const uint8_t *command, size_t size)
{
    uint8_t reply[2];
    return exchange(cfg, command, size, reply, sizeof reply) &&
           reply[0] == 0x3b && reply[1] == 0;
}

static bool program_range(const vscp_msp430_config_t *cfg, const uint8_t *image,
                          uint32_t first, uint32_t end)
{
    for (uint32_t address = first; address < end;) {
        const size_t count = end - address < CHUNK ? end - address : CHUNK;
        const uint8_t low = (uint8_t)address;
        const uint8_t mid = (uint8_t)(address >> 8);
        const uint8_t high = (uint8_t)(address >> 16);
        uint8_t write[CHUNK + 4] = {0x10, low, mid, high};
        const uint8_t read[] = {0x18, low, mid, high, (uint8_t)count, 0};
        uint8_t reply[CHUNK + 1];
        const uint8_t *bytes = image + (address - BASE);
        memcpy(write + 4, bytes, count);
        if (!status(cfg, write, count + 4) ||
            !exchange(cfg, read, sizeof read, reply, count + 1) ||
            reply[0] != 0x3a || memcmp(reply + 1, bytes, count) != 0) {
            return false;
        }
        address += count;
    }
    return true;
}

bool vscp_program_msp430fr5969(void *context, const uint8_t *image, size_t size)
{
    const vscp_msp430_config_t *cfg = context;
    if (!cfg || !cfg->enter || !cfg->restart || !cfg->read || !cfg->write ||
        !image || size != LIMIT - BASE) {
        return false;
    }
    const uint16_t reset = image[RESET_VECTOR - BASE] |
                          ((uint16_t)image[RESET_VECTOR - BASE + 1] << 8);
    if ((reset & 1) || reset < BASE || reset >= SIGNATURES) {
        return false;
    }
    for (size_t i = SIGNATURES - BASE; i < VECTORS - BASE; ++i) {
        if (image[i] != 0xff) {
            return false;
        }
    }
    uint8_t password[33] = {0x11};
    memcpy(password + 1, cfg->password, sizeof cfg->password);
    return cfg->enter(cfg->board) && status(cfg, password, sizeof password) &&
           program_range(cfg, image, BASE, SIGNATURES) &&
           program_range(cfg, image, 0x10000, LIMIT) &&
           program_range(cfg, image, VECTORS, RESET_VECTOR) &&
           program_range(cfg, image, RESET_VECTOR, 0x10000) &&
           cfg->restart(cfg->board);
}
