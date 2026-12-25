# vscp-boot-resident

A portable VSCP bootloader (algorithm 0x00) for a loader that lives in
the node's own flash. The core, `vscp_boot_resident.c/.h`, is plain C99
with no heap, no 64-bit types and no recursion. It builds with XC8 for
PIC18 (about 4.6 KiB in XC8's free mode), avr-gcc (about 4.7 KiB) and
arm-none-eabi-gcc (1.3 KiB for Cortex-M3 with `-Os`). A processor port
supplies three flash functions and the CAN frames.

Ports in this folder:

| Port | Processors | Loader | Application | Build |
| --- | --- | --- | --- | --- |
| [ports/pic18f-ecan](ports/pic18f-ecan/boot_pic18.c) | PIC18F25K80/26K80/45K80/46K80/65K80/66K80 (CAN4VSCP Paris, Kelvin, Beijing, ...) | 0x0000-0x1FFF | 0x2000-0xFEFF (`--codeoffset=0x2000`) | `make` (XC8 v2 or later) |
| [ports/avr-at90can](ports/avr-at90can/boot_at90can.c) | AT90CAN32/64/128 | the 8 KiB boot section (0x1E000 on the AT90CAN128) | from address 0, as usual | `make MCU=at90can128` (avr-gcc or XC8's avr-gcc) |

The STM32F103 has its own loaders, [../vscp-stm32f103-boot-c](../vscp-stm32f103-boot-c/README.md)
and [../vscp-stm32f103-boot](../vscp-stm32f103-boot/README.md).

## How a node is updated

1. The application receives ENTER BOOT LOADER (CLASS1.PROTOCOL, type 12)
   for itself. `vscp_boot_is_enter_for()` checks the nickname, algorithm
   0, the GUID bytes and the page. The application sets the boot flag
   (EEPROM address 0 = 0xFF, the flag the VSCP firmware has always used)
   and resets.
2. The loader starts. With the boot flag set, or with no valid
   application, it stays. It calls `vscp_boot_resident_start()`, which sends
   ACK BOOT LOADER with the block size (256) and the number of blocks of
   the application area. That is the reply the uploader is waiting for.
3. The uploader sends the blocks: START BLOCK, BLOCK DATA chunks, PROGRAM
   BLOCK DATA. The first PROGRAM invalidates the old application (its
   metadata is erased) before any of it is overwritten.
4. ACTIVATE NEW IMAGE with the right CRC: the port's `commit()` checks the
   image, writes its metadata (size and CRC-CCITT of what is in flash),
   and clears the boot flag. The loader sends the ACK, waits until it is
   on the bus and resets. The application starts.

If the session ends without a new image (30 s without an event, or
ABORT) and the old application is still valid, the loader clears the
boot flag and starts it. If the old application was already partly
overwritten, the loader stays and waits for a new upload, also after a
power cycle.

An application that only sets the boot flag does not store who asked.
The loader then starts the session with `VSCP_BOOT_OWNER_ANY` and the
first node that sends START BLOCK or CHECK becomes the owner. Keep only
one update at a time on a CAN segment.

## The core API

```c
#include "vscp_boot_resident.h"

static bool begin(void *ctx);                                   /* invalidate the application */
static bool write(void *ctx, uint32_t offset, const uint8_t *block); /* erase, program, verify 256 bytes */
static bool commit(void *ctx, uint32_t size, uint16_t crc);     /* check and mark valid */

static const vscp_boot_flash_t flash = { NULL, APP_CAPACITY, begin, write, commit };
static vscp_boot_resident_t boot;

vscp_boot_resident_init(&boot, nickname, guid, can_send, NULL, &flash, VSCP_BOOT_SUM_OF_BLOCKS);
vscp_boot_resident_start(&boot, VSCP_BOOT_OWNER_ANY, now_ms);   /* when started by the application */

for (;;) {
  if (can_read(&ev)) {
    if (vscp_boot_resident_receive(&boot, &ev, page, allow_enter, now_ms) == VSCP_BOOT_RESET_AFTER_TX) {
      wait_until_sent();
      reset();
    }
  }
  else {
    vscp_boot_resident_poll(&boot, now_ms);
  }
}
```

- `can_send()` gets each reply as a `vscp_boot_event_t` (class, type,
  sender = the node's nickname, size, data). Send it before returning, in
  order. CAN4VSCP identifier: priority << 26 | class << 16 | type << 8 |
  nickname, extended frame.
- `now_ms` is any millisecond counter. It may wrap.
- `allow_enter` is a local decision to accept ENTER. The CRCs only detect
  transfer errors; anyone on the bus can send an image.
- `VSCP_BOOT_SUM_OF_BLOCKS` or `VSCP_BOOT_WHOLE_IMAGE` selects how the
  ACTIVATE CRC is computed; it must match the uploader.
- `VSCP_BOOT_BLOCK_SIZE` (256) and `VSCP_BOOT_SESSION_TIMEOUT_MS`
  (30000) can be overridden at compile time.

## PIC18F K80 port

- Clock and CAN as on the CAN4VSCP modules: 10 MHz crystal with 4x PLL
  (40 MHz), ECAN on RB2/RB3, 125 kbit/s. The configuration bits are in
  the loader. Build applications without configuration bits, or with the
  same ones.
- Data EEPROM: 0x00 boot flag, 0x01 nickname, 0x11 GUID (16 bytes). These
  are the addresses the Paris/Kelvin firmware uses; override with
  `-DEE_NICKNAME=...`, `-DEE_GUID=...`.
- The interrupt vectors 0x0008 and 0x0018 jump to 0x2008 and 0x2018.
- The metadata row is the last 64 bytes of flash (0xFFC0). For the
  32 KiB parts build with `make FLASH_END=0x8000 MCU=18F25K80`.
- The existing CAN4VSCP firmware is linked for the older VSCP PIC1
  loader (algorithm 1) at 0x0800. To use this loader, link it with
  `--codeoffset=0x2000` and have it start this loader for algorithm 0.

## AT90CAN port

- 16 MHz, 125 kbit/s (`CAN_BT1..3` can be overridden). MOb 0 sends, MObs
  1 and 2 receive extended frames.
- Fuses: BOOTSZ = 4096 words (8 KiB), BOOTRST programmed.
- EEPROM: 0x00 boot flag, 0x01 nickname, 0x11 GUID, as in the AVR
  examples in [../../avr](../../avr).
- The metadata page is the last flash page below the loader (0x1DF00 on
  the AT90CAN128), so the application can be 479 blocks (119.75 KiB).
- The loader turns off the watchdog at start (`.init3`); it resets itself
  through the watchdog.

## Tests

`../tests/test_resident.c` runs the shared protocol suite against the
core with a fake flash, plus the application handoff, an unknown owner,
argument checks, a wrapping millisecond counter and the capacity limit.
The ports are compiled for their targets but not run on the host; they
have not been run on hardware yet.
