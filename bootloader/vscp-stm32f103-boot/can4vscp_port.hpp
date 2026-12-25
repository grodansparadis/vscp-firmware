#pragma once

#include "stm32f1xx_hal.h"
#include "vscp_stm32_boot.hpp"

namespace vscp {

// Call once CAN has been configured and started, with RX FIFO0 polling.
// Remains in the updater until activation or a board reset.
[[noreturn]] void run_can_boot(CAN_HandleTypeDef &can, uint8_t nickname,
                               const std::array<uint8_t, 16> &guid,
                               uint16_t page, Stm32Boot::ActivationCrc mode);

}  // namespace vscp
