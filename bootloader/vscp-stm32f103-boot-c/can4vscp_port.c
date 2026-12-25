#include "can4vscp_port.h"

#include <string.h>

typedef struct {
    CAN_HandleTypeDef *can;
    bool sent;
} transport_t;

static void send(void *context, const vscp_stm32_event_t *event)
{
    transport_t *port = context;
    CAN_TxHeaderTypeDef header = {0};
    header.ExtId = ((uint32_t)(event->vscp_class) << 16) |
                   ((uint32_t)(event->type) << 8) | event->sender;
    header.IDE = CAN_ID_EXT;
    header.RTR = CAN_RTR_DATA;
    header.DLC = event->size;

    uint8_t bytes[8];
    memcpy(bytes, event->data, sizeof bytes);
    uint32_t mailbox;
    port->sent = false;
    if (HAL_CAN_AddTxMessage(port->can, &header, bytes, &mailbox) != HAL_OK) {
        return;
    }
    const uint32_t start = HAL_GetTick();
    while (HAL_CAN_IsTxMessagePending(port->can, mailbox)) {
        if (HAL_GetTick() - start >= 100) {
            HAL_CAN_AbortTxRequest(port->can, mailbox);
            return;
        }
    }
    const uint32_t tx_ok = mailbox == CAN_TX_MAILBOX0 ? CAN_TSR_TXOK0 :
                           mailbox == CAN_TX_MAILBOX1 ? CAN_TSR_TXOK1 : CAN_TSR_TXOK2;
    port->sent = (port->can->Instance->TSR & tx_ok) != 0;
}

_Noreturn void vscp_stm32_run_can_boot(CAN_HandleTypeDef *can, uint8_t nickname,
                               const uint8_t guid[16],
                               uint16_t page, vscp_stm32_crc_mode_t mode)
{
    transport_t port = {.can = can};
    vscp_stm32_boot_t boot;
    vscp_stm32_boot_init(&boot, nickname, guid, send, &port, mode);
    uint32_t last_tick = HAL_GetTick();
    uint64_t elapsed = 0;

    for (;;) {
        const uint32_t now = HAL_GetTick();
        elapsed += now - last_tick;
        last_tick = now;
        vscp_stm32_boot_poll(&boot, elapsed);

        if (HAL_CAN_GetRxFifoFillLevel(can, CAN_RX_FIFO0) == 0) {
            continue;
        }
        CAN_RxHeaderTypeDef header = {0};
        vscp_stm32_event_t event = {0};
        if (HAL_CAN_GetRxMessage(can, CAN_RX_FIFO0, &header, event.data) != HAL_OK ||
            header.IDE != CAN_ID_EXT || header.RTR != CAN_RTR_DATA || header.DLC > 8) {
            continue;
        }
        event.vscp_class = (header.ExtId >> 16) & 0x1ff;
        event.type = (header.ExtId >> 8) & 0xff;
        event.sender = header.ExtId & 0xff;
        event.size = (uint8_t)(header.DLC);
        if (event.sender != nickname &&
            vscp_stm32_boot_receive(&boot, &event, page, true, elapsed) == VSCP_STM32_REBOOT_AFTER_TX &&
            port.sent) {
            NVIC_SystemReset();
        }
    }
}
