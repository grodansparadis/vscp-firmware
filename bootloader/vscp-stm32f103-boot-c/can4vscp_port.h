#ifndef VSCP_STM32_CAN4VSCP_PORT_H
#define VSCP_STM32_CAN4VSCP_PORT_H

#include "stm32f1xx_hal.h"
#include "vscp_stm32_boot.h"

/* CAN must be started, with extended data frames routed to RX FIFO0. */
_Noreturn void vscp_stm32_run_can_boot(CAN_HandleTypeDef *can, uint8_t nickname,
                                     const uint8_t guid[16], uint16_t page,
                                     vscp_stm32_crc_mode_t mode);

#endif
