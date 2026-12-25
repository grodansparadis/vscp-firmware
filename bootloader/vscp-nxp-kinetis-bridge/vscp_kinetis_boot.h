#ifndef VSCP_KINETIS_BOOT_H
#define VSCP_KINETIS_BOOT_H

#include "kinetis_uart.h"

#define VSCP_KINETIS_BLOCK_SIZE 256u

typedef struct {
    uint16_t vscp_class;
    uint16_t type;
    uint8_t sender;
    uint8_t size;
    uint8_t data[8];
} vscp_kinetis_event_t;

typedef enum {
    VSCP_KINETIS_SUM_OF_BLOCKS,
    VSCP_KINETIS_WHOLE_IMAGE
} vscp_kinetis_crc_mode_t;

typedef enum {
    VSCP_KINETIS_IGNORED,
    VSCP_KINETIS_HANDLED,
    VSCP_KINETIS_RESET_AFTER_TX
} vscp_kinetis_action_t;

/* The event pointer is valid only for the duration of the callback. */
typedef void (*vscp_kinetis_send_fn)(void *context, const vscp_kinetis_event_t *event);

typedef struct {
    uint8_t nickname;
    uint8_t guid[16];
    vscp_kinetis_send_fn send;
    void *context;
    const kinetis_uart_t *uart;
    uint8_t *staging;
    size_t image_size;
    vscp_kinetis_crc_mode_t mode;
    bool active;
    bool writing;
    bool receiving;
    bool reboot_pending;
    uint8_t owner;
    uint64_t last_ms;
    uint32_t next_block;
    size_t used;
    uint16_t sum;
    uint16_t image_crc;
    uint8_t block[VSCP_KINETIS_BLOCK_SIZE];
} vscp_kinetis_boot_t;

bool vscp_kinetis_boot_init(vscp_kinetis_boot_t *boot, uint8_t nickname,
                         const uint8_t guid[16], vscp_kinetis_send_fn send,
                         void *context, vscp_kinetis_crc_mode_t mode, const kinetis_uart_t *uart, uint8_t *staging, size_t image_size,
                         size_t staging_size);

/* Call from a single task with monotonic time and a non-reentrant send callback. */
vscp_kinetis_action_t vscp_kinetis_boot_receive(vscp_kinetis_boot_t *boot,
                                          const vscp_kinetis_event_t *event,
                                          uint16_t page, bool allow_enter, uint64_t now_ms);
void vscp_kinetis_boot_poll(vscp_kinetis_boot_t *boot, uint64_t now_ms);
void vscp_kinetis_boot_abort(vscp_kinetis_boot_t *boot);

#endif
