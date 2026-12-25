#include "can4vscp_port.hpp"

namespace vscp {
namespace {
struct Transport {
    CAN_HandleTypeDef &can;
    bool sent{};
};

void send(void *context, const Event &event)
{
    auto &port = *static_cast<Transport *>(context);
    CAN_TxHeaderTypeDef header{};
    header.ExtId = (static_cast<uint32_t>(event.vscp_class) << 16) |
                   (static_cast<uint32_t>(event.type) << 8) | event.sender;
    header.IDE = CAN_ID_EXT;
    header.RTR = CAN_RTR_DATA;
    header.DLC = event.size;

    auto bytes = event.data;
    uint32_t mailbox;
    port.sent = false;
    if (HAL_CAN_AddTxMessage(&port.can, &header, bytes.data(), &mailbox) != HAL_OK) {
        return;
    }
    const uint32_t start = HAL_GetTick();
    while (HAL_CAN_IsTxMessagePending(&port.can, mailbox)) {
        if (HAL_GetTick() - start >= 100) {
            HAL_CAN_AbortTxRequest(&port.can, mailbox);
            return;
        }
    }
    const uint32_t tx_ok = mailbox == CAN_TX_MAILBOX0 ? CAN_TSR_TXOK0 :
                           mailbox == CAN_TX_MAILBOX1 ? CAN_TSR_TXOK1 : CAN_TSR_TXOK2;
    port.sent = (port.can.Instance->TSR & tx_ok) != 0;
}
}  // namespace

[[noreturn]] void run_can_boot(CAN_HandleTypeDef &can, uint8_t nickname,
                               const std::array<uint8_t, 16> &guid,
                               uint16_t page, Stm32Boot::ActivationCrc mode)
{
    Transport port{can};
    Stm32Boot boot(nickname, guid, send, &port, mode);
    uint32_t last_tick = HAL_GetTick();
    uint64_t elapsed = 0;

    for (;;) {
        const uint32_t now = HAL_GetTick();
        elapsed += now - last_tick;
        last_tick = now;
        boot.poll(elapsed);

        if (HAL_CAN_GetRxFifoFillLevel(&can, CAN_RX_FIFO0) == 0) {
            continue;
        }
        CAN_RxHeaderTypeDef header{};
        Event event{};
        if (HAL_CAN_GetRxMessage(&can, CAN_RX_FIFO0, &header, event.data.data()) != HAL_OK ||
            header.IDE != CAN_ID_EXT || header.RTR != CAN_RTR_DATA || header.DLC > 8) {
            continue;
        }
        event.vscp_class = (header.ExtId >> 16) & 0x1ff;
        event.type = (header.ExtId >> 8) & 0xff;
        event.sender = header.ExtId & 0xff;
        event.size = static_cast<uint8_t>(header.DLC);
        if (event.sender != nickname &&
            boot.receive(event, page, true, elapsed) == Stm32Boot::Action::RebootAfterTx &&
            port.sent) {
            NVIC_SystemReset();
        }
    }
}
}  // namespace vscp
