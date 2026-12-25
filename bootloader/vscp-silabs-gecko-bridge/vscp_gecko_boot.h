#ifndef VSCP_GECKO_BOOT_H
#define VSCP_GECKO_BOOT_H

#include "gecko_xmodem.h"

#define VSCP_GECKO_BLOCK_SIZE 256u

typedef struct {
    uint16_t vscp_class;
    uint16_t type;
    uint8_t sender;
    uint8_t size;
    uint8_t data[8];
} vscp_gecko_event_t;

typedef enum {
    VSCP_GECKO_SUM_OF_BLOCKS,
    VSCP_GECKO_WHOLE_IMAGE
} vscp_gecko_crc_mode_t;

typedef enum {
    VSCP_GECKO_IGNORED,
    VSCP_GECKO_HANDLED,
    VSCP_GECKO_RUN_AFTER_TX
} vscp_gecko_action_t;

/* The event pointer is valid only for the duration of the callback. */
typedef void (*vscp_gecko_send_fn)(void *context, const vscp_gecko_event_t *event);

typedef struct {
    uint8_t nickname;
    uint8_t guid[16];
    vscp_gecko_send_fn send;
    void *context;
    const gecko_uart_t *uart;
    uint8_t *staging;
    size_t gbl_size;
    vscp_gecko_crc_mode_t mode;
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
    uint8_t block[VSCP_GECKO_BLOCK_SIZE];
} vscp_gecko_boot_t;

bool vscp_gecko_boot_init(vscp_gecko_boot_t *boot, uint8_t nickname,
                         const uint8_t guid[16], vscp_gecko_send_fn send,
                         void *context, vscp_gecko_crc_mode_t mode, const gecko_uart_t *uart, uint8_t *staging, size_t gbl_size,
                         size_t staging_size);

/* Call from a single task with monotonic time and a non-reentrant send callback. */
vscp_gecko_action_t vscp_gecko_boot_receive(vscp_gecko_boot_t *boot,
                                          const vscp_gecko_event_t *event,
                                          uint16_t page, bool allow_enter, uint64_t now_ms);
void vscp_gecko_boot_poll(vscp_gecko_boot_t *boot, uint64_t now_ms);
void vscp_gecko_boot_abort(vscp_gecko_boot_t *boot);

#endif
