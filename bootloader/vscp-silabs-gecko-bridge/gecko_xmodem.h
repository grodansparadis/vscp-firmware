#ifndef GECKO_XMODEM_H
#define GECKO_XMODEM_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *context;
    /* Enter Gecko bootloader, wait for startup and drain stale input. */
    bool (*enter)(void *context);
    bool (*write)(void *context, const uint8_t *bytes, size_t size, uint32_t timeout_ms);
    bool (*read_byte)(void *context, uint8_t *byte, uint32_t timeout_ms);
    uint64_t (*now_ms)(void *context);
} gecko_uart_t;

bool gecko_upload(const gecko_uart_t *uart, const uint8_t *gbl, size_t size);
/* Call after successful upload and delivery of the VSCP activation ACK. */
bool gecko_run(const gecko_uart_t *uart);

#endif
