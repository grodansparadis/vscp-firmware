#ifndef VSCP_FIRMWARE_BACKENDS_H
#define VSCP_FIRMWARE_BACKENDS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    VSCP_LPC55S69, VSCP_ARDUINO_DUE, VSCP_RENESAS_RA_UART, VSCP_CH32V307
} vscp_tool_target_t;

typedef struct {
    vscp_tool_target_t target;
    const char *executable; /* Absolute, locally configured path. */
    const char *port;      /* Absolute path to a dedicated serial port. */
    uint32_t timeout_ms;   /* Per subprocess. */
    size_t max_image_size; /* Locally configured application region or HEX file bound. */
    void *board;
    bool (*enter)(void *board);
    bool (*restart)(void *board); /* Required for LPC55, RA and CH32. */
} vscp_tool_config_t;

bool vscp_program_with_tool(void *context, const uint8_t *image, size_t size);

typedef struct {
    void *board;
    bool (*enter)(void *board);
    bool (*restart)(void *board);
    bool (*write)(void *board, const uint8_t *data, size_t size, uint32_t timeout_ms);
    bool (*read)(void *board, uint8_t *data, size_t size, uint32_t timeout_ms);
    uint8_t password[32]; /* Current target BSL password from local provisioning. */
} vscp_msp430_config_t;

bool vscp_program_msp430fr5969(void *context, const uint8_t *image, size_t size);

#endif
