#include "vscp_gateway_boot.h"

#include <string.h>

enum BootEventType {
    TYPE_ENTER = 12, TYPE_BOOT_ACK = 13, TYPE_BOOT_NACK = 14, TYPE_START = 15, TYPE_DATA = 16,
    TYPE_BLOCK_ACK = 17, TYPE_PROGRAM = 19, TYPE_PROGRAM_ACK = 20, TYPE_PROGRAM_NACK = 21,
    TYPE_ACTIVATE = 22, TYPE_ACTIVATE_ACK = 48, TYPE_ACTIVATE_NACK = 49,
    TYPE_START_ACK = 50, TYPE_START_NACK = 51, TYPE_CHUNK_ACK = 52, TYPE_CHUNK_NACK = 53,
    TYPE_CHECK = 54, TYPE_ABORT = 55, TYPE_ABORT_ACK = 56
};

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)(p[0]) << 24) | ((uint32_t)(p[1]) << 16) |
           ((uint32_t)(p[2]) << 8) | p[3];
}

static void write_be32(uint8_t *p, uint32_t value)
{
    for (int i = 3; i >= 0; --i) {
        p[i] = (uint8_t)(value);
        value >>= 8;
    }
}

static uint16_t crc16(uint16_t crc, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        crc ^= (uint16_t)(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            const uint16_t shifted = (uint16_t)(crc << 1);
            crc = (crc & 0x8000) ? shifted ^ 0x1021 : shifted;
        }
    }
    return crc;
}

bool vscp_gateway_boot_init(vscp_gateway_boot_t *boot, uint8_t nickname,
                         const uint8_t guid[16], vscp_gateway_send_fn send,
                         void *context, vscp_gateway_crc_mode_t mode, vscp_gateway_program_fn program, void *program_context,
                          uint8_t *staging, size_t package_size,
                         size_t staging_size)
{
    *boot = (vscp_gateway_boot_t){0};
    boot->nickname = nickname;
    memcpy(boot->guid, guid, sizeof boot->guid);
    boot->send = send;
    boot->context = context;
    boot->mode = mode;
    if (!program ||
        !send || !staging || !package_size || package_size > staging_size ||
        package_size > UINT32_MAX) {
        return false;
    }
    boot->program = program;
    boot->program_context = program_context;
    boot->staging = staging;
    boot->package_size = package_size;
    boot->image_crc = 0xffff;
    return true;
}

void vscp_gateway_boot_abort(vscp_gateway_boot_t *boot)
{
    if (boot->completed) {
        return;
    }
    boot->active = false;
    boot->writing = false;
    boot->receiving = false;
    boot->next_block = 0;
    boot->used = 0;
    boot->sum = 0;
    boot->image_crc = 0xffff;
}

void vscp_gateway_boot_poll(vscp_gateway_boot_t *boot, uint64_t now_ms)
{
    if (boot->active && now_ms - boot->last_ms >= 120000) {
        vscp_gateway_boot_abort(boot);
    }
}

static void reply(vscp_gateway_boot_t *boot, uint16_t type, const uint8_t *data, uint8_t size)
{
    vscp_gateway_event_t out = {0};
    out.type = type;
    out.sender = boot->nickname;
    out.size = size;
    if (size) {
        memcpy(out.data, data, size);
    }
    boot->send(boot->context, &out);
}

static void advertise(vscp_gateway_boot_t *boot)
{
    uint8_t response[8];
    write_be32(response, VSCP_GATEWAY_BLOCK_SIZE);
    write_be32(response + 4, ((boot->package_size - 1) / VSCP_GATEWAY_BLOCK_SIZE + 1));
    reply(boot, TYPE_BOOT_ACK, response, sizeof response);
}

vscp_gateway_action_t vscp_gateway_boot_receive(vscp_gateway_boot_t *boot,
                                          const vscp_gateway_event_t *event,
                                          uint16_t page, bool allow_enter, uint64_t now_ms)
{
    vscp_gateway_boot_poll(boot, now_ms);
    if (event->vscp_class != 0 || event->size > sizeof event->data) {
        return VSCP_GATEWAY_IGNORED;
    }
    if (boot->completed) {
        if (event->sender == boot->owner && event->type == TYPE_ACTIVATE && event->size == 2 &&
            ((uint16_t)(event->data[0]) << 8 | event->data[1]) ==
                (boot->mode == VSCP_GATEWAY_SUM_OF_BLOCKS ? boot->sum : boot->image_crc)) {
            reply(boot, TYPE_ACTIVATE_ACK, NULL, 0);
            return VSCP_GATEWAY_HANDLED;
        }
        return VSCP_GATEWAY_IGNORED;
    }

    const uint8_t *data = event->data;
    if (event->type == TYPE_ENTER) {
        if (event->size != 8 || data[0] != boot->nickname ||
            data[2] != boot->guid[0] || data[3] != boot->guid[3] ||
            data[4] != boot->guid[5] || data[5] != boot->guid[7] ||
            data[6] != (page >> 8) || data[7] != (page & 0xff)) {
            return VSCP_GATEWAY_IGNORED;
        }
        if (data[1] != 0 || !allow_enter || !boot->package_size || (boot->active && event->sender != boot->owner)) {
            reply(boot, TYPE_BOOT_NACK, NULL, 0);
            return VSCP_GATEWAY_HANDLED;
        }
        if (!boot->active) {
            boot->active = true;
            boot->owner = event->sender;
        }
        boot->last_ms = now_ms;
        advertise(boot);
        return VSCP_GATEWAY_HANDLED;
    }

    if (!boot->active || event->sender != boot->owner) {
        return VSCP_GATEWAY_IGNORED;
    }

    switch (event->type) {
    case TYPE_CHECK:
        advertise(boot);
        break;
    case TYPE_ABORT:
        vscp_gateway_boot_abort(boot);
        reply(boot, TYPE_ABORT_ACK, NULL, 0);
        break;
    case TYPE_START:
        if (event->size < 4 || event->size > 6 || read_be32(data) != boot->next_block ||
            boot->next_block >= ((boot->package_size - 1) / VSCP_GATEWAY_BLOCK_SIZE + 1) ||
            (event->size >= 5 && data[4] != 0) || (event->size == 6 && data[5] != 0)) {
            reply(boot, TYPE_START_NACK, NULL, 0);
            break;
        }
        boot->used = 0;
        boot->receiving = true;
        reply(boot, TYPE_START_ACK, NULL, 0);
        break;
    case TYPE_DATA:
        if (!boot->receiving || !event->size || event->size > sizeof boot->block - boot->used) {
            reply(boot, TYPE_CHUNK_NACK, NULL, 0);
            break;
        }
        memcpy(boot->block + boot->used, data, event->size);
        boot->used += event->size;
        reply(boot, TYPE_CHUNK_ACK, NULL, 0);
        if (boot->used == sizeof boot->block) {
            const uint16_t crc = crc16(0xffff, boot->block, sizeof boot->block);
            uint8_t response[6] = {(uint8_t)(crc >> 8), (uint8_t)(crc)};
            write_be32(response + 2, boot->next_block);
            reply(boot, TYPE_BLOCK_ACK, response, sizeof response);
        }
        break;
    case TYPE_PROGRAM: {
        const uint32_t index = event->size == 4 ? read_be32(data) : boot->next_block;
        uint8_t failure[5] = {1};
        write_be32(failure + 1, index);
        if (event->size == 4 && !boot->receiving && boot->next_block && index == boot->next_block - 1) {
            reply(boot, TYPE_PROGRAM_ACK, data, 4);
            break;
        }
        if (event->size != 4 || !boot->receiving || index != boot->next_block || boot->used != sizeof boot->block) {
            reply(boot, TYPE_PROGRAM_NACK, failure, sizeof failure);
            break;
        }
        const size_t offset = (size_t)index * VSCP_GATEWAY_BLOCK_SIZE;
        const size_t remaining = boot->package_size - offset;
        const size_t count = remaining < sizeof boot->block ? remaining : sizeof boot->block;
        for (size_t i = count; i < sizeof boot->block; ++i) {
            if (boot->block[i] != 0xff) {
                boot->receiving = false;
                reply(boot, TYPE_PROGRAM_NACK, failure, sizeof failure);
                return VSCP_GATEWAY_HANDLED;
            }
        }
        memcpy(boot->staging + offset, boot->block, count);
        boot->writing = true;
        boot->sum = (uint16_t)(boot->sum + crc16(0xffff, boot->block, sizeof boot->block));
        boot->image_crc = crc16(boot->image_crc, boot->block, sizeof boot->block);
        ++boot->next_block;
        boot->receiving = false;
        reply(boot, TYPE_PROGRAM_ACK, data, 4);
        break;
    }
    case TYPE_ACTIVATE: {
        const uint16_t expected = boot->mode == VSCP_GATEWAY_SUM_OF_BLOCKS ? boot->sum : boot->image_crc;
        if (event->size != 2 || boot->receiving || !boot->writing ||
            boot->next_block != ((boot->package_size - 1) / VSCP_GATEWAY_BLOCK_SIZE + 1) ||
            ((uint16_t)(data[0]) << 8 | data[1]) != expected) {
            reply(boot, TYPE_ACTIVATE_NACK, NULL, 0);
            break;
        }
        if (!boot->program(boot->program_context, boot->staging, boot->package_size)) {
            vscp_gateway_boot_abort(boot);
            reply(boot, TYPE_ACTIVATE_NACK, NULL, 0);
            return VSCP_GATEWAY_HANDLED;
        }
        boot->writing = false;
        boot->active = false;
        boot->completed = true;
        reply(boot, TYPE_ACTIVATE_ACK, NULL, 0);
        return VSCP_GATEWAY_HANDLED;
    }
    default:
        return VSCP_GATEWAY_IGNORED;
    }
    boot->last_ms = now_ms;
    return VSCP_GATEWAY_HANDLED;
}
