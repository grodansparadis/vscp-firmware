#ifndef VSCP_NRFUTIL_POSIX_H
#define VSCP_NRFUTIL_POSIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *executable; /* Trusted absolute path to the modern nrfutil. */
    const char *port;       /* UART adapter path, typically /dev/ttyACM0. */
    uint32_t baud_rate;
    uint32_t timeout_ms;   /* Timeout for the Nordic command. */
    void *entry_context;
    bool (*enter_dfu)(void *context); /* Board-specific, bounded callback. */
} vscp_nrfutil_config_t;

/* A vscp_nordic_dfu_fn implementation for Linux/POSIX. */
bool vscp_nrfutil_serial_dfu(void *context, const uint8_t *package, size_t size);

#endif
