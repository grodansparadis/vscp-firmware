#ifndef VSCP_PICOTOOL_POSIX_H
#define VSCP_PICOTOOL_POSIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    VSCP_PICO_RP2040,
    VSCP_PICO_RP2350
} vscp_pico_chip_t;

typedef struct {
    const char *executable; /* Trusted absolute path to Raspberry Pi picotool. */
    vscp_pico_chip_t chip;
    uint32_t timeout_ms;
    void *entry_context;
    /* Enter BOOTSEL and resolve the intended device's current USB coordinates. */
    bool (*enter_bootsel)(void *context, unsigned *bus, unsigned *address);
} vscp_picotool_config_t;

/* A vscp_pico_update_fn implementation for Linux/POSIX. */
bool vscp_picotool_load(void *context, const uint8_t *uf2, size_t size);

#endif
