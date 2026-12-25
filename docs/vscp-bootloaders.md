# vscp-bootloaders

Last updated: 2026-12-25

The bootloader packages in the [bootloader](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader) folder of this repository.

Firmware update over VSCP for many processors. Every package here speaks
the same VSCP bootloader protocol (algorithm 0x00, CLASS1.PROTOCOL), so
one uploader (VSCP Works, or any tool that follows the sequence below)
updates all of them.

There are three kinds of package:

- **Resident loaders** live in the node's own flash and write its
  application area.
- **OTA** (ESP32): the running application writes the other OTA slot.
- **Bridges/gateways** run on a separate gateway (a Linux box, or a
  microcontroller with CAN and a UART or USB link to the target). They
  take the image over CAN4VSCP and program the target through the
  target's own factory loader (ROM bootloader, BSL, DFU) or a vendor tool.
  The target needs no VSCP code at all.

## Packages

| Folder | Kind | Processors | Programs through |
| --- | --- | --- | --- |
| [vscp-boot-resident](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-boot-resident) | resident, portable C99 core | any; ports for **PIC18F K80 (ECAN)** and **AT90CAN32/64/128** | the node's own flash |
| [vscp-stm32f103-boot-c](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-stm32f103-boot-c) | resident, C11 | STM32F103C8/CB (Blue Pill) with bxCAN | STM32 HAL flash |
| [vscp-stm32f103-boot](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-stm32f103-boot) | resident, C++17 | same as above | same as above |
| [vscp-esp32-ota](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-esp32-ota) | OTA, C++17, ESP-IDF component | ESP32 family | ESP-IDF OTA (`esp_ota_*`) |
| [vscp-stm32-rom-bridge](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-stm32-rom-bridge) | bridge, C11 | STM32 with the USART system memory loader (profiles: F103C8, F401RE) | ST AN3155 over UART |
| [vscp-nxp-kinetis-bridge](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-nxp-kinetis-bridge) | bridge, C11 | Kinetis KL27 ROM (and other parts with the same UART MCU bootloader) | NXP MCU bootloader framing over UART |
| [vscp-silabs-gecko-bridge](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-silabs-gecko-bridge) | bridge, C11 | EFR32/EFM32 with the Gecko UART XMODEM bootloader | XMODEM-CRC (AN1084) |
| [vscp-nordic-nrf52-bridge](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-nordic-nrf52-bridge) | bridge, C11, Linux/POSIX | nRF52832/nRF52840 with the nRF5 SDK Secure DFU UART bootloader | `nrfutil nrf5sdk-tools dfu serial` |
| [vscp-raspberry-pi-pico-bridge](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-raspberry-pi-pico-bridge) | bridge, C11, Linux/POSIX | RP2040, RP2350 (Pico, Pico 2) | `picotool load` over USB BOOTSEL |
| [vscp-bootloader-gateways](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/vscp-bootloader-gateways) | bridge, C11, Linux/POSIX | LPC55S69, Arduino Due (SAM3X8E), Renesas RA4M1, CH32V307, MSP430FR5969 | `blhost`, `bossac`, `rfp-cli`, `wchisp`; MSP430 UART BSL in C |

The older generic Level I/II loader with `vscpboot_*` callbacks is in
[../src/vscp-bootloader.c](https://github.com/grodansparadis/vscp-firmware/blob/master/src/vscp-bootloader.c) ([docs](vscp-bootloader.md)).

## The protocol

All events are CLASS1.PROTOCOL (class 0). Multi-byte numbers are
big-endian. A node answers only the uploader (the *owner*) that started
the session.

| Type | Event | Direction | Data |
| --- | --- | --- | --- |
| 12 | ENTER BOOT LOADER | host → node | nickname, algorithm (0), GUID[0], GUID[3], GUID[5], GUID[7], page select MSB, LSB |
| 13 | ACK BOOT LOADER | node → host | block size (4), number of blocks (4) |
| 14 | NACK BOOT LOADER | node → host | |
| 15 | START BLOCK | host → node | block number (4), memory type (1, 0 = program flash), bank (1, 0); 4 to 6 bytes |
| 50 / 51 | START BLOCK ACK / NACK | node → host | |
| 16 | BLOCK DATA | host → node | 1 to 8 bytes of the block |
| 52 / 53 | BLOCK CHUNK ACK / NACK | node → host | |
| 17 | BLOCK DATA ACK | node → host | after the last chunk of a block: CRC (2), block number (4) |
| 19 | PROGRAM BLOCK DATA | host → node | block number (4) |
| 20 / 21 | PROGRAM BLOCK DATA ACK / NACK | node → host | ACK: block number (4); NACK: 1, block number (4) |
| 22 | ACTIVATE NEW IMAGE | host → node | activation CRC (2) |
| 48 / 49 | ACTIVATE NEW IMAGE ACK / NACK | node → host | |
| 54 | BOOT LOADER CHECK | host → node | the node repeats its ACK BOOT LOADER |
| 55 / 56 | BOOT LOADER ABORT / ACK | | |

- Blocks are 256 bytes and come in order from block 0. The last block is
  padded with 0xFF. Staging bridges check that the padding past the
  configured image size is 0xFF.
- CRC: CRC-CCITT, polynomial 0x1021, initial value 0xFFFF, no
  reflection, no final XOR (`crcFast()` in the VSCP library). The block
  CRC is over the 256 bytes of the block.
- Activation CRC: either the sum of all block CRCs modulo 65536
  (`SUM_OF_BLOCKS`, the default) or one CRC over the whole padded image
  (`WHOLE_IMAGE`). Node and uploader must use the same mode.
- A lost PROGRAM ACK is handled: a repeated PROGRAM for the block just
  written is acknowledged again without writing. A repeated ACTIVATE after
  success is acknowledged again.
- A session ends after 30 s (resident, ESP32) or 120 s (bridges) without
  an event from the owner, on ABORT, or after ACTIVATE.
- The CRCs detect transfer errors. They do not authenticate the image.
  Allow ENTER only on a local decision (a jumper, a button, a
  maintenance mode; the `allow_enter` argument), and use signed images
  where the target supports them (ESP-IDF secure boot, Nordic Secure DFU,
  RP2350 secure boot, Gecko signed GBL).

### Uploading with VSCP Works or the VSCP library

The VSCP library's `CBootDevice_VSCP` (used by VSCP Works' bootloader
wizard) sends the whole sequence above, ACTIVATE NEW IMAGE included,
since the vscp library change of 2026-12-25 (VSCP Works releases after
v26.12.33). Older versions stop after the last PROGRAM BLOCK; with them,
send ACTIVATE (type 22, with the activation CRC) yourself, for example
with VSCP Works' session window, or the node never uses the new image.

- ACTIVATE carries the sum of the block CRCs (`SUM_OF_BLOCKS`, the
  default). The uploader does not do `WHOLE_IMAGE`: a node set to it
  NACKs the ACTIVATE.
- ENTER BOOT LOADER goes to the running application. If no ACK BOOT
  LOADER comes within 5 s, the uploader sends ENTER once more, so a
  loader that starts without a session (the STM32F103 loaders) gets an
  ENTER of its own. The resident loaders in `vscp-boot-resident` answer
  the first one (`vscp_boot_resident_start()`).
- The uploader waits 60 s for ACTIVATE ACK (a bridge answers after it
  has programmed its target) and 10 s for PROGRAM BLOCK ACK; a program
  can set other times (`setActivateTimeout()`, `setProgramTimeout()`).

See [../docs/vscp-bootloader-host-sequence.md](vscp-bootloader-host-sequence.md)
for the host side in detail.

## Tests

[bootloader/tests](https://github.com/grodansparadis/vscp-firmware/tree/master/bootloader/tests) holds host tests for every package. A simulated uploader
follows `CBootDevice_VSCP`'s sequence (plus ACTIVATE) and a shared
protocol suite runs against each loader: full uploads in both CRC modes,
ENTER for other nodes, refused ENTER, one owner per session, START, DATA
and PROGRAM checks, lost PROGRAM ACK, wrong activation CRC, upload
without ACTIVATE, ABORT, inactivity timeout and backend failures.
Each package's back end is tested too:

- the resident cores on a fake flash, and the STM32F103 loaders on a fake
  HAL whose flash is mapped at the real address 0x08000000 (vectors,
  CRC-32 metadata, erase, lock, the jump);
- the ESP32 component on a fake `esp_ota_ops.h`;
- the bridges against simulated targets: an STM32 AN3155 ROM, a KL27 ROM,
  a Gecko XMODEM bootloader and an MSP430 BSL;
- the tool back ends against a fake tool (command lines, Intel HEX,
  read-back compare, failures, timeouts that kill the tool).

```
cmake -S bootloader/tests -B build-boot-tests
cmake --build build-boot-tests -j4
ctest --test-dir build-boot-tests --output-on-failure
```

The PIC18 and AVR ports of `vscp-boot-resident` are built with XC8 and
avr-gcc (see their Makefiles); they are not run on the host.

## Changes to the unpacked packages

The packages came as zip files. Changes made when they were added here:

- `vscp-stm32f103-boot-c/stm32f103_flash.c` and
  `vscp-stm32f103-boot/stm32f103_flash.cpp`: with `VSCP_STM32_HOST_TEST`
  defined, the ARM-only branch to the application calls
  `vscp_stm32_host_branch()` from the fake HAL instead, so the tests can
  build the flash code on a PC. Firmware builds are unchanged.
