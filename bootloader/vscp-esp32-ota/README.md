# VSCP bootloader interface for ESP32

Copy this directory into an ESP-IDF project's `components/` directory. It
implements VSCP algorithm 0x00, CLASS1.PROTOCOL, with CAN4VSCP-sized payloads.
The running application receives VSCP events and writes the next OTA partition.
After validation, ESP-IDF selects that partition in `otadata` and its standard
second-stage bootloader starts the new application on reset.

## Wire it into your node

Use an OTA partition table with `otadata` and two application OTA slots,
each large enough for the application including final block padding. The
ESP-IDF built-in “Factory app, two OTA definitions” is a starting point.
Provision the original application and partition table through normal ESP-IDF flashing.

1. Construct one `vscp::Esp32Ota` with your node's nickname, full GUID, and
   send callback. Make the callback copy replies into the transport immediately
   and preserve order. For CAN4VSCP, encode priority, class 0, type and the node's
   nickname in a VSCP extended CAN identifier using your existing encoder.
2. Call `receive(event, page, allow_enter, now_ms)` from a single task. Pass
   the source nickname from the incoming frame, the current 16-bit page-select
   register, authorization to enter update mode, and monotonic milliseconds.
   Drop remote CAN frames and your own TX echoes before dispatch. The authorization
   input can come from a local service switch or authenticated maintenance session.
   An 8-bit CAN nickname is only a routing identifier.
3. While `active()` is true, suspend ordinary VSCP application processing.
   Call `poll(now_ms)` periodically even if the bus goes quiet. The session
   expires after 30 seconds of inactivity.
4. On `Action::RebootAfterTx`, wait until the transport has finished sending the
   activation ACK, then call `esp_restart()` from `esp_system.h`. A duplicate
   activation from the owner can obtain another ACK before reboot.
5. When ESP-IDF rollback is enabled, the new application should run its startup
   checks and call `esp_ota_mark_app_valid_cancel_rollback()` after they pass.
   For deployed nodes, use signed images verified by ESP-IDF.

## Upload sequence

Send the ESP-IDF application .bin (for example `build/my_app.bin`). The
format is a raw ESP application image, starting at logical block zero.
The host pads the last 256-byte block with 0xFF, and sends each block once
starting at block zero, in order, with memory type and bank both zero.

| Operation | Request type | Success reply |
| --- | --- | --- |
| Enter | 12 | 13, block size and count, each unsigned 32-bit big-endian |
| Start block | 15 | 50 |
| Send 1–8 bytes | 16 | 52 for every chunk, followed by 17 when the block is full |
| Program block | 19 | 20, block index in unsigned 32-bit big-endian |
| Activate | 22 | 48, then reboot |
| Check session | 54 | 13 |
| Abort session | 55 | 56 |

The complete-block ACK carries the block CRC followed by the 32-bit block
index, both big-endian. Verify the CRC before requesting programming.
CRC-CCITT uses polynomial 0x1021, initial value 0xFFFF, and no reflection
or final XOR. For activation, send a big-endian 16-bit value. The default
`SumOfBlocks` adds the per-block CRCs modulo 65536, as described in the
CLASS1.PROTOCOL specification. Select `WholeImage` for a host that uses
one continuous CRC across all programmed bytes, including final padding.

After a lost chunk or full-block ACK, issue START again for the same
uncommitted block and retransmit it from byte zero. Chunk events carry
no sequence number. After a lost PROGRAM ACK, repeat PROGRAM for that
index. After a flash failure or session expiry, re-enter and resume at
block zero. On a shared CAN bus, enable boot mode on one target at a
time because subsequent transfer events carry no destination nickname.

This component implements the documented Class 1 exchange. The upstream
firmware host guide also describes a per-chunk type 17 ACK convention.
Matching the activation CRC alone does not adapt such a host to the
type 52 chunk ACK and six-byte type 17 complete-block ACK used here.
Interoperability with a particular VSCP Works+ build requires checking
that build's uploader and image-file support.

## Sources

- [VSCP CLASS1.PROTOCOL](https://github.com/grodansparadis/vscp-doc-spec/blob/master/class1.protocol.md)
- [VSCP host bootloader sequence](https://github.com/grodansparadis/vscp-firmware/blob/master/docs/vscp-bootloader-host-sequence.md)
- [ESP-IDF OTA APIs and rollback](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/system/ota.html)
