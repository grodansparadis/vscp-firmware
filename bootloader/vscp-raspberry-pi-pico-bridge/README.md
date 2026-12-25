# VSCP bootloader gateway for Raspberry Pi Pico processors

C11 CAN4VSCP gateway for the RP2040 (Pico/Pico W) and RP2350
(Pico 2/Pico 2 W), using the chip's ROM USB BOOTSEL loader.
The CAN network connects to the gateway. A separate USB link connects
the gateway to the Pico. The target needs only its factory ROM loader.

The gateway stages the complete UF2 before touching the target and
checks the UF2 block framing and processor family. On VSCP activation
it invokes Raspberry Pi's picotool to load, verify, and execute the
image. It sends a positive activation reply after picotool succeeds.

## Gateway integration

1. Install a USB-enabled version of picotool that supports your chip.
   Give the gateway access to the BOOTSEL USB interface. On Linux,
   install the picotool udev rules and grant the gateway user access.
2. Build the appropriate flash application UF2 in the Pico SDK, for
   example with `PICO_BOARD=pico` or `PICO_BOARD=pico2`. For RP2350,
   the UF2 must also match the board's architecture, partition layout,
   and any configured boot security policy. The gateway leaves
   picotool's partition selection and ROM policy checks in effect.
3. Connect the target over USB. Hold BOOTSEL while resetting or plugging
   in the board, then release the button. A deployed gateway can instead
   use a board-specific entry mechanism. Your callback should ensure that
   the intended target is in BOOTSEL, wait for enumeration, and return its
   current USB bus and address. The address can change on each entry.
   Resolve it from the intended physical connection before each upload.
   The adapter also filters on Raspberry Pi's default ROM VID and the
   selected chip's PID. Boards with custom ROM USB IDs need adaptation.
4. Allocate staging RAM at least as large as the UF2. Pass the exact
   firmware file length, which must be a nonzero multiple of 512 bytes.

       vscp_picotool_config_t config = {
           .executable = "/usr/bin/picotool",
           .chip = VSCP_PICO_RP2040,  /* or VSCP_PICO_RP2350 */
           .timeout_ms = 120000,
           .entry_context = board_context,
           .enter_bootsel = enter_board_bootsel,
       };
       vscp_pico_boot_t boot;
       if (!vscp_pico_boot_init(&boot, nickname, guid, send_vscp, can_context,
                                VSCP_PICO_SUM_OF_BLOCKS, vscp_picotool_load,
                                &config, staging, uf2_size, staging_size)) {
           return;
       }

5. Dispatch decoded events through `vscp_pico_boot_receive()` from
   a single worker, and call `vscp_pico_boot_poll()` during idle time.
   Pass an authorization decision, target page-select register, and
   monotonic milliseconds. Keep the staging buffer and callback contexts
   alive for the session. ACTIVATE blocks during target entry and the
   whole USB operation. Allow enough time on the uploader.
6. On success picotool requests a reboot into the loaded image before
   the VSCP reply. Check application startup separately. Repeating an
   accepted ACTIVATE resends the acknowledgment without loading again.
   After a failed activation, restage the image from block zero and put
   the target into BOOTSEL again. Reinitialize for each new update.

The VSCP state machine is portable C11. The bundled subprocess backend
uses POSIX APIs. A gateway on another platform can provide its own
synchronous USB update callback.

## VSCP wire behavior

Use CLASS1.PROTOCOL, algorithm 0x00, memory type and bank zero. Send
the UF2 file verbatim in ascending 256-byte VSCP blocks from block zero.
Each 512-byte UF2 record occupies exactly two VSCP blocks, so there
is no final transport padding. Update one target per CAN segment.

| Request | Successful reply |
| --- | --- |
| Enter (12) | Boot ACK (13), block size and required block count as big-endian uint32 |
| Start (15) | Start ACK (50) |
| Chunk (16) | Chunk ACK (52), then completed-block CRC and index (17) |
| Program (19) | Program ACK (20) after staging the block |
| Activate (22) | Activate ACK (48) after picotool succeeds |
| Check (54) | Boot ACK (13) |
| Abort (55) | Abort ACK (56) |

Type 17 carries a big-endian CRC-CCITT and big-endian uint32 index.
CRC-CCITT uses polynomial 0x1021 and initial value 0xFFFF. Activation
uses the sum of block CRCs modulo 65536 by default or a continuous
CRC with `VSCP_PICO_WHOLE_IMAGE`. If a chunk ACK is lost, restart the
uncommitted block. Repeat PROGRAM if its ACK was lost. Keep the updater
on a controlled maintenance link. CRCs and CAN nicknames do not
authenticate firmware.

## References

- [Raspberry Pi picotool](https://github.com/raspberrypi/picotool)
- [Getting started with Raspberry Pi Pico-series](https://datasheets.raspberrypi.org/pico/getting_started_with_pico.pdf)
- [RP2350 datasheet](https://pip-assets.raspberrypi.com/categories/1214-rp2350/documents/RP-008373-DS-2-rp2350-datasheet.pdf)
- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
