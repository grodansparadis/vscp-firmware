#ifndef KINETIS_UART_H
#define KINETIS_UART_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *context;
    /* Enter the ROM loader and drain stale serial input. */
    bool (*enter)(void *context);
    /* Transfer exactly size bytes or report failure by the deadline. */
    bool (*write)(void *context, const uint8_t *bytes, size_t size, uint32_t timeout_ms);
    bool (*read)(void *context, uint8_t *bytes, size_t size, uint32_t timeout_ms);
} kinetis_uart_t;

/* KL27 legacy internal-flash command format. Image is linked at address zero. */
bool kinetis_upload(const kinetis_uart_t *uart, const uint8_t *image, size_t size);

#endif
