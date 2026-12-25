# VSCP to NXP Kinetis ROM Bootloader

C11 gateway component for Kinetis devices with NXP's framed UART MCU
Bootloader, using the **Kinetis KL27 ROM** as the reference. The gateway
receives CAN4VSCP Class 1 algorithm 0x00 events and programs the target
over a separate UART connection. Check the reference manual for the exact
part and package. Other Kinetis devices can have different ROM interfaces,
commands, flash layouts or no equivalent UART ROM loader. This backend
uses the legacy internal-flash command format and flash base zero.

## Gateway hookup

- Supply decoded VSCP events and a send callback for Class 1 protocol replies.
- Supply exact-length UART read and write callbacks with bounded timeouts.
  Configure the port and signals for the exact target module. Cross TX/RX
  and share ground. Select the KL27 bootloader LPUART pins for your package.
  The gateway sends the NXP Ping packet, which the ROM uses for autobaud.
- Implement the UART enter callback to request ROM boot, reset if needed,
  and drain stale serial input. Boot entry depends on the KL27 boot pin and
  flash options, or can be provided by the running application. Check the
  board's reset and boot configuration before deploying.
- Allocate RAM at least as large as the image. Initialize each session
  with the exact image size in bytes from local deployment metadata.

      vscp_kinetis_boot_t boot;
      if (!vscp_kinetis_boot_init(&boot, nickname, guid, send_vscp, context,
                                  VSCP_KINETIS_SUM_OF_BLOCKS, &uart, staging,
                                  image_size, staging_size)) {
          return;
      }

Call vscp_kinetis_boot_receive() and vscp_kinetis_boot_poll() from one
worker with monotonic milliseconds. Authorize boot entry via allow_enter.
Activation is synchronous and may take the duration of a complete erase,
write and readback. Set the VSCP activation timeout accordingly. After
VSCP_KINETIS_RESET_AFTER_TX, wait for the VSCP ACK to finish transmission,
then restore normal boot selection and reset the target. A duplicate
activation while still in the completed session re-ACKs without writing
again. Reinitialize the session for future updates.

## Image and flash behavior

Use a flat binary linked at zero, including the vector table and the
16-byte Kinetis flash configuration field at 0x400. The exact image
length must be a multiple of four. NXP writes and reads the actual
image bytes. VSCP transport padding is discarded.

Before erasing, the gateway validates the ROM Ping CRC, checks for the
required commands, and reads the flash base, capacity, sector size and
maximum packet size from the target. It reads the existing flash
configuration field and requires the image to preserve it byte for byte,
with FSEC equal to 0xFE. This is a field updater for boards already
provisioned with that setting. An initial image or a change to security
or boot options belongs in the board's provisioning workflow.

The updater erases only sectors touched by the image and verifies each
sector's programmed bytes through ReadMemory. Reserve the entire last
touched sector for the application. A power interruption after erasure
can leave the application unusable or the flash configuration field
erased. Keep a working board recovery path before deploying. After a
failed activation, start a new VSCP transfer from zero. If flash
configuration was disturbed, recover through the board's provisioning path.

## VSCP wire behavior

Send the flat image in ascending 256-byte blocks, padded with 0xFF in
the final block. Use memory type and bank zero. Address type 12 with
the nickname, GUID bytes 0, 3, 5 and 7, and matching page select. Use
only one bootloading target per CAN segment.

| Request | Successful reply |
| --- | --- |
| Enter (12) | Boot ACK (13), block size and required block count as big-endian uint32 |
| Start (15) | Start ACK (50) |
| Chunk (16) | Chunk ACK (52), then completed-block CRC and index (17) |
| Program (19) | Program ACK (20) after staging the block |
| Activate (22) | Activate ACK (48) after target write and readback |
| Check (54) | Boot ACK (13) |
| Abort (55) | Abort ACK (56) |

VSCP uses CRC-CCITT with initial value 0xFFFF. Activation uses the sum
of the block CRCs modulo 65536 by default, or a continuous CRC over
the padded blocks with VSCP_KINETIS_WHOLE_IMAGE. NXP UART frame CRCs
use initial value zero. If a VSCP chunk ACK is lost, restart that
uncommitted block. Repeat PROGRAM if its ACK was lost. Use a controlled
maintenance link because CRCs and CAN nicknames do not authenticate images.

## References

- [NXP KL27 reference manual, Kinetis ROM Bootloader chapter](https://www.nxp.com/docs/pcn_attachments/17082_KL27P64M48SF6RM.pdf)
- [NXP MCU Bootloader reference manual](https://www.nxp.com/docs/en/reference-manual/MCUBOOTRM.pdf)
- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
