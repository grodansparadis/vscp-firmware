#ifndef VSCP_GATEWAY_BOOT_H
#define VSCP_GATEWAY_BOOT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VSCP_GATEWAY_BLOCK_SIZE 256u

typedef struct {
    uint16_t vscp_class;
    uint16_t type;
    uint8_t sender;
    uint8_t size;
    uint8_t data[8];
} vscp_gateway_event_t;

typedef enum {
    VSCP_GATEWAY_SUM_OF_BLOCKS,
    VSCP_GATEWAY_WHOLE_IMAGE
} vscp_gateway_crc_mode_t;

typedef enum {
    VSCP_GATEWAY_IGNORED,
    VSCP_GATEWAY_HANDLED
} vscp_gateway_action_t;

/* The event pointer is valid only for the duration of the callback. */
typedef void (*vscp_gateway_send_fn)(void *context, const vscp_gateway_event_t *event);

/* Transfer the complete firmware image and report whether programming succeeded. */
typedef bool (*vscp_gateway_program_fn)(void *context, const uint8_t *package, size_t size);

typedef struct {
    uint8_t nickname;
    uint8_t guid[16];
    vscp_gateway_send_fn send;
    void *context;
    vscp_gateway_program_fn program;
    void *program_context;
    uint8_t *staging;
    size_t package_size;
    vscp_gateway_crc_mode_t mode;
    bool active;
    bool writing;
    bool receiving;
    bool completed;
    uint8_t owner;
    uint64_t last_ms;
    uint32_t next_block;
    size_t used;
    uint16_t sum;
    uint16_t image_crc;
    uint8_t block[VSCP_GATEWAY_BLOCK_SIZE];
} vscp_gateway_boot_t;

bool vscp_gateway_boot_init(vscp_gateway_boot_t *boot, uint8_t nickname,
                         const uint8_t guid[16], vscp_gateway_send_fn send,
                         void *context, vscp_gateway_crc_mode_t mode, vscp_gateway_program_fn program, void *program_context,
                          uint8_t *staging, size_t package_size,
                         size_t staging_size);

/* Call from a single task with monotonic time and a non-reentrant send callback. */
vscp_gateway_action_t vscp_gateway_boot_receive(vscp_gateway_boot_t *boot,
                                          const vscp_gateway_event_t *event,
                                          uint16_t page, bool allow_enter, uint64_t now_ms);
void vscp_gateway_boot_poll(vscp_gateway_boot_t *boot, uint64_t now_ms);
void vscp_gateway_boot_abort(vscp_gateway_boot_t *boot);

#endif
