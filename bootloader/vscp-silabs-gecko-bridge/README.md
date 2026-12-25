# VSCP to Silicon Labs Gecko Bootloader

C11 gateway component for EFR32 and EFM32 boards running the standalone
Gecko **UART XMODEM** bootloader described in Silicon Labs AN1084.
Use a board with that bootloader already installed, or provision it once
using Simplicity Studio and SWD. Confirm the installed bootloader
configuration for your exact board. BGAPI UART DFU, SPI, and application
storage bootloaders use different interfaces.

The gateway receives VSCP Class 1 bootloader events and stages the full
GBL before entering the target bootloader. This keeps CAN transfer delays
out of the time-sensitive UART transfer. At activation the gateway
uploads the staged GBL with XMODEM-CRC. It sends VSCP activation ACK only
after the target reports a successful upload and returns to its menu.

## Integration

1. Build an application-only GBL using the tools for your target and SDK.
   Match the installed bootloader's signing and encryption policy.
2. Configure UART and target boot entry. A common configuration is
   115200 baud, 8-N-1, no flow control. Match the bootloader's actual
   settings. Cross TX/RX and share ground. For GPIO activation, assert
   the bootloader's configured GPIO across reset. Release it after entry.
   Provide the callbacks declared in `gecko_xmodem.h`. UART writes must
   send the full buffer within the supplied timeout and the clock must
   be monotonic. The boot-entry callback waits for startup and drains
   stale input. The gateway requests the menu with carriage return.
3. Initialize the session with the exact GBL byte count from local
   deployment metadata and a staging buffer at least that large.
   The buffer and UART callback table must outlive the session.

       vscp_gecko_boot_t boot;
       if (!vscp_gecko_boot_init(&boot, nickname, guid, send_vscp, context,
                                 VSCP_GECKO_SUM_OF_BLOCKS, &uart, staging,
                                 gbl_size, staging_size)) {
           return;
       }

4. Feed decoded VSCP Class 1 events into `vscp_gecko_boot_receive()`
   from one worker. Pass authorization in `allow_enter`, and the target
   page-select value and monotonic milliseconds. Call
   `vscp_gecko_boot_poll()` even when idle. Run activation in worker
   context because it blocks for the full UART upload. Set the VSCP
   activation response timeout to cover that upload for the image size
   and UART speed. The CAN receive path must tolerate queued traffic.
5. On `VSCP_GECKO_RUN_AFTER_TX`, wait for the VSCP activation ACK to
   finish transmitting, then call `gecko_run(&uart)` to send menu option
   2. Check application startup separately. If the VSCP ACK was lost,
   a repeated activation request can acknowledge the completed upload
   again without reflashing. If the upload fails, the activation NACK
   allows a retry of the same staged image from UART block one. For a
   new image, initialize a new session with its exact size.

## VSCP wire behavior

Upload the GBL from logical block zero in ascending 256-byte blocks.
Pad the final VSCP block with 0xFF; the gateway discards these padding
bytes before making 128-byte XMODEM frames. Keep one target in update
mode on a shared CAN segment.

| Request type | Successful reply |
| --- | --- |
| Enter (12) | Boot ACK (13), block size and required block count as big-endian uint32 values |
| Start (15) | Start ACK (50) |
| Chunk (16) | Chunk ACK (52), then completed block CRC and index (17) |
| Program (19) | Program ACK (20) after staging the block |
| Activate (22) | Activate ACK (48) after confirmed Gecko upload |
| Check (54) | Boot ACK (13) |
| Abort (55) | Abort ACK (56) |

Use memory type and bank zero. The initial type 12 uses algorithm
0x00, the target nickname, GUID bytes 0, 3, 5 and 7, and matching page.
The VSCP block CRC uses polynomial 0x1021 and initial value 0xFFFF.
Activation uses either the sum of padded block CRCs modulo 65536
or, with `VSCP_GECKO_WHOLE_IMAGE`, one continuous CRC over padded
VSCP blocks. UART frame CRCs use XMODEM's initial value of zero.
If a VSCP chunk ACK is lost, restart the uncommitted block.

During UART upload, an interruption can leave the target without a
bootable application. Use the bootloader's configured recovery entry
and retry. CAN nicknames and CRCs do not authenticate firmware.

## References

- [Silicon Labs AN1084](https://www.silabs.com/documents/public/application-notes/an1084-gecko-bootloader-emberznet-silicon-labs-thread.pdf)
- [Silicon Labs UG489](https://www.silabs.com/documents/public/user-guides/ug489-gecko-bootloader-user-guide-gsdk-4.pdf)
- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
