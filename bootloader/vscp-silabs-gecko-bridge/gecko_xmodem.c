#include "gecko_xmodem.h"
#include <string.h>

enum { SOH = 1, EOT = 4, ACK = 6, NAK = 0x15,
       PAYLOAD_SIZE = 128, IO_TIMEOUT_MS = 500, MAX_ATTEMPTS = 5 };

static bool send_byte(const gecko_uart_t *uart, uint8_t byte)
{
    return uart->write(uart->context, &byte, 1, IO_TIMEOUT_MS);
}

static bool wait_text(const gecko_uart_t *uart, const char *text, uint32_t timeout)
{
    const uint64_t start = uart->now_ms(uart->context);
    size_t matched = 0;
    for (;;) {
        const uint64_t elapsed = uart->now_ms(uart->context) - start;
        uint8_t byte;
        if (elapsed >= timeout ||
            !uart->read_byte(uart->context, &byte, timeout - (uint32_t)elapsed)) {
            return false;
        }
        if (byte == (uint8_t)text[matched]) {
            if (!text[++matched]) {
                return true;
            }
        } else {
            matched = byte == (uint8_t)text[0] ? 1u : 0u;
        }
    }
}

static uint16_t xmodem_crc(const uint8_t *data)
{
    uint16_t crc = 0;
    for (size_t i = 0; i < PAYLOAD_SIZE; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
        }
    }
    return crc;
}

static bool send_frame(const gecko_uart_t *uart, const uint8_t *frame, size_t size,
                       bool first, bool final)
{
    for (int i = 0; i < MAX_ATTEMPTS; ++i) {
        uint8_t response;
        if (!uart->write(uart->context, frame, size, IO_TIMEOUT_MS)) {
            return false;
        }
        /* Avoid injecting a duplicate data frame after an ambiguous timeout. */
        const uint64_t start = uart->now_ms(uart->context);
        do {
            const uint64_t elapsed = uart->now_ms(uart->context) - start;
            if (elapsed >= IO_TIMEOUT_MS ||
                !uart->read_byte(uart->context, &response, IO_TIMEOUT_MS - (uint32_t)elapsed)) {
                return false;
            }
        } while (first && response == 'C');
        if (response == ACK) {
            return true;
        }
        if (response != NAK) {
            return false;
        }
        /* Some receivers NAK the first EOT and ACK the second. */
        if (final && i == 1) {
            return false;
        }
    }
    return false;
}

bool gecko_upload(const gecko_uart_t *uart, const uint8_t *gbl, size_t size)
{
    if (!uart || !uart->enter || !uart->write || !uart->read_byte || !uart->now_ms ||
        !gbl || !size || !uart->enter(uart->context) || !send_byte(uart, '\r') ||
        !wait_text(uart, "BL >", 3000) || !send_byte(uart, '1') ||
        !wait_text(uart, "C", 3000)) {
        return false;
    }

    uint8_t sequence = 1;
    bool first = true;
    while (size) {
        uint8_t frame[3 + PAYLOAD_SIZE + 2] = {SOH, sequence, (uint8_t)~sequence};
        const size_t count = size < PAYLOAD_SIZE ? size : PAYLOAD_SIZE;
        memset(frame + 3, 0xff, PAYLOAD_SIZE);
        memcpy(frame + 3, gbl, count);
        const uint16_t crc = xmodem_crc(frame + 3);
        frame[3 + PAYLOAD_SIZE] = (uint8_t)(crc >> 8);
        frame[4 + PAYLOAD_SIZE] = (uint8_t)crc;
        if (!send_frame(uart, frame, sizeof frame, first, false)) {
            return false;
        }
        first = false;
        ++sequence;
        gbl += count;
        size -= count;
    }

    const uint8_t eot = EOT;
    return send_frame(uart, &eot, 1, false, true) &&
           wait_text(uart, "Serial upload complete", 5000) &&
           wait_text(uart, "BL >", 3000);
}

bool gecko_run(const gecko_uart_t *uart)
{
    return uart && uart->write && send_byte(uart, '2');
}
