# VSCP to Nordic nRF52 Secure DFU

This C11 gateway stages a signed Nordic DFU ZIP received over CAN4VSCP
and passes it to Nordic's serial DFU tool. The reference target is an
nRF52840 DK running the nRF5 SDK 17.1 Secure DFU UART bootloader
(`pca10056_uart`). The nRF52832 DK UART example (`pca10040_uart`) uses the
same workflow with a package built for that target.

The target needs the nRF5 SDK UART Secure DFU bootloader provisioned.
A blank chip needs initial provisioning, normally via SWD. A board
running MCUboot with MCUmgr/SMP or a different Nordic DFU interface
requires a corresponding backend. This implementation uses UART DFU
through a serial adapter or DK virtual COM port.

## Build and configure the gateway

1. On the Linux gateway, install Nordic nRF Util with the
   `nrf5sdk-tools` command and add the C sources to the gateway build.
   Check the tool with `nrfutil nrf5sdk-tools dfu serial --help`.
2. Build a signed application DFU ZIP for the exact target and its
   provisioned key, hardware version and SoftDevice requirements.
   Supply the gateway with the exact ZIP byte count and a staging buffer
   at least that large. Use an application-only package for this workflow.
3. Configure the UART adapter and implement the bounded DFU-entry callback.
   For Nordic's reference DK example, hold Button 4 during reset and
   release it once DFU mode is entered. The UART pins and hardware flow
   control depend on the target build. Match your Nordic tool's serial
   settings to that build. The supplied adapter passes the configured
   port and baud rate and uses the tool's defaults for other options.

       vscp_nrfutil_config_t config = {
           .executable = "/path/to/nrfutil",
           .port = "/dev/ttyACM0",
           .baud_rate = 115200,
           .timeout_ms = 120000,
           .entry_context = board_context,
           .enter_dfu = enter_board_dfu,
       };
       vscp_nordic_boot_t boot;
       if (!vscp_nordic_boot_init(&boot, nickname, guid, send_vscp, can_context,
                                  VSCP_NORDIC_SUM_OF_BLOCKS,
                                  vscp_nrfutil_serial_dfu, &config,
                                  staging, zip_size, staging_size)) {
           return;
       }

4. Feed decoded VSCP Class 1 events into `vscp_nordic_boot_receive()`.
   Pass authorization in `allow_enter`, plus the target page-select
   value and monotonic milliseconds. Call `vscp_nordic_boot_poll()`
   during idle periods. Use one worker and keep the staging buffer,
   callback contexts and configuration alive for the session.
5. The activation request blocks until the tool exits or times out.
   Allow enough time for target entry and the full serial upload in
   the uploader's activation deadline. The supplied adapter invokes
   nRF Util directly and maintains temporary package data in a private
   directory. It reports success on a zero exit status. Nordic DFU
   handles target activation and reset, so the gateway does not issue
   another reset after acknowledging. Check application startup separately.

The VSCP state machine is portable C11. A different host can supply
its own synchronous DFU callback in place of the POSIX adapter.

## Wire behavior

Send the unmodified ZIP bytes in ascending 256-byte VSCP blocks from
block zero. Pad the final VSCP block with 0xFF. The gateway strips that
transport padding before invoking Nordic DFU. Use algorithm 0x00,
memory type and bank zero, and operate one bootloading target per CAN
segment.

| Request | Successful reply |
| --- | --- |
| Enter (12) | Boot ACK (13), block size and required block count as big-endian uint32 |
| Start (15) | Start ACK (50) |
| Chunk (16) | Chunk ACK (52), then completed-block CRC and index (17) |
| Program (19) | Program ACK (20) after staging the block |
| Activate (22) | Activate ACK (48) after Nordic DFU succeeds |
| Check (54) | Boot ACK (13) |
| Abort (55) | Abort ACK (56) |

VSCP uses CRC-CCITT with initial value 0xFFFF. Activation uses the sum
of the block CRCs modulo 65536, or a continuous CRC over padded blocks
with `VSCP_NORDIC_WHOLE_IMAGE`. If a chunk ACK is lost, restart that
uncommitted block. Repeat PROGRAM if its ACK was lost. After successful
DFU, a repeated activation request re-ACKs without running the tool
again. After DFU failure or timeout, start a new VSCP transfer from
zero. Reinitialize the gateway session for each new update.

## References

- [Nordic nRF5 SDK 17.1 Secure DFU Bootloader](https://docs.nordicsemi.com/r/bundle/nrf5_sdk_v17.1.0/page/sdk_app_serial_dfu_bootloader.html)
- [Nordic nRF Util DFU over serial UART](https://docs.nordicsemi.com/r/bundle/nrfutil/page/nrfutil-nrf5sdk-tools/nrfutil-nrf5sdk-tools-dfu.html/dfu-over-a-serial-uart-connection)
- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
