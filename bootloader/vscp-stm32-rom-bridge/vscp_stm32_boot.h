#ifndef VSCP_STM32_BOOT_H
#define VSCP_STM32_BOOT_H

#include "stm32_rom.h"

typedef struct {
    uint16_t vscp_class;
    uint16_t type;
    uint8_t sender;
    uint8_t size;
    uint8_t data[8];
} vscp_stm32_event_t;

typedef enum {
    VSCP_STM32_SUM_OF_BLOCKS,
    VSCP_STM32_WHOLE_IMAGE
} vscp_stm32_crc_mode_t;

typedef enum {
    VSCP_STM32_IGNORED,
    VSCP_STM32_HANDLED,
    VSCP_STM32_REBOOT_AFTER_TX
} vscp_stm32_action_t;

/* The event pointer is valid only for the duration of the callback. */
typedef void (*vscp_stm32_send_fn)(void *context, const vscp_stm32_event_t *event);

typedef struct {
    uint8_t nickname;
    uint8_t guid[16];
    vscp_stm32_send_fn send;
    void *context;
    stm32_rom_t *rom;
    vscp_stm32_crc_mode_t mode;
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
    uint8_t block[VSCP_STM32_BLOCK_SIZE];
} vscp_stm32_boot_t;

void vscp_stm32_boot_init(vscp_stm32_boot_t *boot, uint8_t nickname,
                         const uint8_t guid[16], vscp_stm32_send_fn send,
                         void *context, vscp_stm32_crc_mode_t mode, stm32_rom_t *rom);

/* Call from a single task with monotonic time and a non-reentrant send callback. */
vscp_stm32_action_t vscp_stm32_boot_receive(vscp_stm32_boot_t *boot,
                                          const vscp_stm32_event_t *event,
                                          uint16_t page, bool allow_enter, uint64_t now_ms);
void vscp_stm32_boot_poll(vscp_stm32_boot_t *boot, uint64_t now_ms);
void vscp_stm32_boot_abort(vscp_stm32_boot_t *boot);

#endif
