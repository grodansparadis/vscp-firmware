# VSCP to STM32 factory USART bootloader bridge

C11 component for a separate CAN4VSCP gateway or a host program with a
CAN interface, UART, and control of the target's boot mode and reset.
It receives the same VSCP Class 1 algorithm 0x00 events as the resident
loader and translates program requests into ST's AN3155 USART protocol.
The target runs its factory loader in system memory. The bridge itself
can run on any platform that supplies its C callbacks.

## Target support

Select an exact flash profile. The bridge checks Get ID and discovers
the ROM's supported commands before it erases anything. A ROM product ID
can cover more than one device or flash size. Match the profile to the
actual part, flash size, bank mode, and allowed erase range.

| Example profile | Target flash range | Erase geometry |
| --- | --- | --- |
| `stm32_rom_f103c8` | 64 KiB from `0x08000000` | 64 × 1 KiB pages |
| `stm32_rom_f401re` | 512 KiB from `0x08000000` | Eight variable-size sectors |

For another target, check the exact part in AN2606 for the USART
pins and system-memory entry pattern. Define a profile with the chip
ID, programming base, and the flash erase units in address order.
The units must be contiguous, start on a real erase boundary, and
identify the indices used by the ROM for the selected bank layout.
The bridge requires standard framed Get, Get ID, Read Memory, Write
Memory, and either Erase (0x43) or Extended Erase (0x44) over USART.
Targets exposing only USB DFU, CAN/FDCAN, another USART command variant,
or no usable Read Memory command require a different backend.

## Gateway integration

1. Configure the UART per AN2606 and AN3155 for your target. Typical
   AN3155 settings are 115200 baud, 8 data bits, even parity, one stop
   bit and no flow control. With STM32 HAL USART settings this commonly
   means a 9-bit word length with parity enabled. Cross TX/RX and share
   ground with the target. On the STM32F103C8 the factory UART is
   USART1 on PA9 TX and PA10 RX.
2. Implement the `stm32_rom_io_t` read and write callbacks as bounded,
   exact-length transfers. Implement `enter` to select system memory,
   pulse target reset, wait for the ROM to be ready and drain stale
   UART input. On the usual Blue Pill BOOT0/BOOT1 arrangement, keep
   BOOT1 low and assert BOOT0 for this reset. The bridge sends sync
   byte 0x7F itself. Keep system-memory boot selected throughout the
   update, including on an aborted or failed transfer.
3. Initialize the ROM backend and VSCP state with one instance per target.

       stm32_rom_t rom;
       vscp_stm32_boot_t boot;
       if (!stm32_rom_init(&rom, &uart_io, &stm32_rom_f103c8)) {
           /* Report invalid gateway configuration. */
           return;
       }
       vscp_stm32_boot_init(&boot, nickname, guid, send_vscp, context,
                            VSCP_STM32_SUM_OF_BLOCKS, &rom);

4. Route VSCP events to `vscp_stm32_boot_receive()` from a single worker.
   Pass an authorization decision in `allow_enter` and monotonic
   milliseconds in `now_ms`. Call `vscp_stm32_boot_poll()` during idle
   periods. Inactive transfers expire after 120 seconds. The send callback emits CLASS1.PROTOCOL replies from the
   gateway's assigned target nickname. The first PROGRAM request
   synchronizes and probes the ROM, and each first block in a new unit
   can block on erase. Size the host's PROGRAM ACK timeout for board
   reset, synchronization, up to 30 seconds for one erase, and write
   and readback. Keep the UART callbacks out of interrupt context.
5. On `VSCP_STM32_REBOOT_AFTER_TX`, wait for the activation ACK to finish
   transmitting, select normal flash boot and reset the target. If
   transmission fails, the same activation request can retrieve a new ACK.
   After a successful target reset, reinitialize the VSCP session for future updates.
   Use an application linked at the profile base, with the normal reset
   vector at the target's configured flash boot address. The bridge
   verifies bytes and the transfer CRC. Application startup remains a
   separate check.

## VSCP wire behavior

Upload a flat application binary in ascending 256-byte blocks, beginning
at logical block zero. Pad the final block with 0xFF. The gateway must
be the only recipient in update mode on the chosen CAN segment.

| Request | Successful reply |
| --- | --- |
| Enter (12) | Boot ACK (13), 32-bit block size and count, big-endian |
| Start (15) | Start ACK (50) |
| Chunk (16) | Chunk ACK (52), then block ACK (17) on the final chunk |
| Program (19) | Program ACK (20) with block index after UART readback |
| Activate (22) | Activate ACK (48), then gateway resets target |
| Check (54) | Boot ACK (13) |
| Abort (55) | Abort ACK (56) |

Type 17 carries a big-endian CRC-CCITT followed by a big-endian 32-bit
block index. CRC-CCITT uses polynomial 0x1021 and initial value 0xFFFF
with no reflection or final XOR. For activation, send the 16-bit sum of
block CRCs modulo 65536, or use `VSCP_STM32_WHOLE_IMAGE` for one
continuous CRC over the padded image. After a lost chunk ACK, restart the
uncommitted block. After a lost PROGRAM ACK, repeat PROGRAM for that
index. After a UART failure, re-enter and restart from block zero.

The bridge erases whole touched pages or sectors, including bytes after
the final padded block within the last touched unit. Reserve those units
for firmware. The previous firmware may be unusable after the first
erase, so keep the target in ROM mode after a failure and retry. The bridge
uses no mass erase or protection-change commands. Use it on a controlled
maintenance link. CAN nicknames and CRCs provide no authentication.

## Specifications

- [ST AN2606, STM32 system-memory boot mode](https://www.st.com/resource/en/application_note/an2606-introduction-to-system-memory-boot-mode-stmicroelectronics.pdf)
- [ST AN3155, STM32 USART bootloader protocol](https://www.st.com/resource/en/application_note/an3155-usart-protocol-used-in-the-stm32-bootloader-stmicroelectronics.pdf)
- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
