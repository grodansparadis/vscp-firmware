# vscp-can4vscp-adapter

Last updated: 2026-12-09

`src/vscp-can4vscp-adapter.c` and `src/vscp-can4vscp-adapter.h` are the
adapter (microcontroller) end of the CAN4VSCP serial protocol: the protocol
a host such as the
[vscpl1drv-can4vscp](https://github.com/grodansparadis/vscpl1drv-can4vscp)
CANAL driver uses to talk to a serial CAN adapter such as the
[Frankfurt RS-232](https://github.com/grodansparadis/can4vscp-frankfurt-rs232).

With it, a microcontroller with a UART and a CAN controller becomes a
CAN4VSCP adapter. The module:

- decodes the frames the host sends (byte stuffing, CRC, sequence numbers)
- carries out commands (open, listen only, loopback, close, filters and
  masks) and configuration requests (working mode, timestamps, baud rate)
- sends CAN frames from the host on the bus and answers with ACK or NACK
- forwards received CAN frames to the host, several per frame when the
  host allows it, with or without timestamps

All hardware access is done through callbacks, so the module has no
platform code. It uses no dynamic memory, no global state and no CRC
table (the CRC is computed bit by bit), and builds with XC8 for PIC18 as
well as with GCC. A minimal PIC18F26K80 program with it takes about 4 KB
of flash and 220 bytes of RAM.

The host end is `src/vscp/common/vscp-can4vscp-serial.cpp` in the
[vscp](https://github.com/grodansparadis/vscp) repository. The protocol
constants here have the same names and values.

---

## The protocol

The host and the adapter exchange frames over a serial line (8N1; the
Frankfurt RS-232 starts at 115200 baud). Every frame has the same layout:

```
DLE STX | type | channel | seq | size MSB | size LSB | payload ... | crc | DLE ETX
```

| Field | Size | Meaning |
|---|---|---|
| `DLE STX` | 2 | Start of frame (`0x10 0x02`) |
| type | 1 | Frame type, `VSCP_SERIAL_DRIVER_FRAME_TYPE_...` in `vscp-serial.h` |
| channel | 1 | Always zero |
| seq | 1 | Sequence number |
| size | 2 | Number of payload bytes, MSB first |
| payload | size | Depends on the frame type |
| crc | 1 | CRC-8 over type to last payload byte |
| `DLE ETX` | 2 | End of frame (`0x10 0x03`) |

**Byte stuffing.** Every byte between `DLE STX` and `DLE ETX` that is a
`DLE` (`0x10`) is sent twice. The receiver turns `DLE DLE` back into one
`0x10`. A `DLE STX` inside a frame starts a new frame (the partial one is
dropped). A `DLE` followed by anything other than `STX`, `ETX` or `DLE`
is an error and the frame is dropped.

**CRC.** CRC-8 with polynomial x^8 + x^2 + x + 1 (`0x07`), start value
zero, no reflection and no final XOR, computed over the destuffed bytes
from type to the last payload byte. An escaped `DLE` counts once. The CRC
over a whole destuffed frame, CRC byte included, is zero.

**Sequence numbers.** Each side numbers the frames it starts with its own
8-bit counter. A reply (ACK, NACK, command reply, error, capabilities
response) carries the sequence number of the frame it answers.

### Host to adapter

| Frame type | Payload | Adapter answers |
|---|---|---|
| `NOOP` (0) | none | ACK |
| `CANAL` (2) | CAN id (4 bytes, MSB first), data (0-8 bytes). The number of data bytes is size - 4 | ACK when the frame was queued for transmission, NACK if it could not be sent or the interface is closed or listen only |
| `CONFIGURE` (3) | code, value | ACK or NACK, see below |
| `CAPS_REQUEST` (8) | max VSCP events, max CAN frames the host accepts in one frame | `CAPS_RESPONSE` |
| `COMMAND` (255) | command, parameters | `COMMAND_REPLY` with the payload { reply code, command }; NACK for an unknown command |

Frames with a bad CRC, or a size that does not match the payload, are
NACKed. Unknown frame types give an `ERROR` frame with the error code
`VSCP_SERIAL_DRIVER_ERROR_UNKNOWN_OPERATION`. The other VSCP serial frame
types (VSCP events, poll, multi frames from the host) are NACKed.

**Commands** (reply code 0 is OK, 1 is error):

| Command | Code | Parameters |
|---|---|---|
| `NOOP` | 0 | none |
| `OPEN` | 1 | none. CAN interface on, normal mode |
| `LISTEN` | 2 | none. CAN interface on, listen only (never transmits, not even ACK bits) |
| `LOOPBACK` | 3 | none. CAN interface in loopback mode |
| `CLOSE` | 4 | none. CAN interface off |
| `SET_FILTER` | 5 | index (0-15 on the Frankfurt RS-232), filter (4 bytes, MSB first), persistent (0/1) |
| `SET_MASK` | 6 | index (0-1 on the Frankfurt RS-232), mask (4 bytes, MSB first), persistent (0/1) |

**Configuration** (`CONFIGURE` frames, the value is one byte):

| Code | Name | Value |
|---|---|---|
| 0 | `NOOP` | none |
| 1 | `MODE` | working mode: 0 verbose, 1 VSCP (this protocol), 2 SLCAN, 3 VSCP node |
| 2 | `TIMESTAMP` | 0 off, 1 on: CAN frames to the host carry a timestamp |
| 3 | `BAUDRATE` | serial baud rate code, see below. The adapter sends the ACK at the old rate, then switches; the host switches when it has the ACK |

**Baud rate codes:**

| Code | Baud | Code | Baud | Code | Baud |
|---|---|---|---|---|---|
| 0 | 115200 | 5 | 500000 | 10 | 19200 |
| 1 | 128000 | 6 | 625000 | 11 | 38400 |
| 2 | 230400 | 7 | 921600 | 12 | 57600 |
| 3 | 256000 | 8 | 1000000 | | |
| 4 | 460800 | 9 | 9600 | | |

### Adapter to host

| Frame type | Payload |
|---|---|
| `CANAL` (2) | one received CAN frame: id (4 bytes), dlc (1), data (dlc bytes) |
| `CANAL_TIMESTAMP` (11) | id (4), timestamp (4, microseconds, MSB first), dlc (1), data |
| `MULTI_FRAME_CANAL` (6) | several CAN frames, each id, dlc, data |
| `MULTI_FRAME_CANAL_TIMESTAMP` (12) | several CAN frames, each id, timestamp, dlc, data |
| `CAPS_RESPONSE` (9) | max VSCP events and max CAN frames the adapter accepts in one frame, two 16-bit values, MSB first. The Frankfurt RS-232 firmware sends two 8-bit values instead |
| `ACK` (251), `NACK` (252) | none |
| `COMMAND_REPLY` (254) | reply code, command |
| `ERROR` (253) | error code |

Note that a `CANAL` frame from the adapter has a dlc byte, while a `CANAL`
frame from the host does not. All CAN ids are 29-bit extended ids. The
adapter only sends multi frames after the host has said, in a
capabilities request, that it accepts more than one CAN frame per frame.
The host does not ACK CAN frames from the adapter.

### A typical session

1. Host: `COMMAND NOOP` until the adapter replies (it may still be starting).
2. Host: `CONFIGURE BAUDRATE` if a higher rate is wanted, then switches its own rate.
3. Host: `CAPS_REQUEST` { 1, 10 }; adapter: `CAPS_RESPONSE`.
4. Host: `COMMAND OPEN` (or `LISTEN` or `LOOPBACK`); adapter: `COMMAND_REPLY` { 0, 1 }.
5. CAN traffic both ways: `CANAL` frames from the host (each ACKed or
   NACKed), `CANAL`/`MULTI_FRAME_CANAL` frames from the adapter.
6. Host: `COMMAND CLOSE`.

---

## Using the module

Add `src/vscp-can4vscp-adapter.c` to the project and `src` to the include
path (the module includes `vscp-serial.h`).

### Configuration

Two defines can be changed. They set the size and layout of the context
structure, so every file that includes `vscp-can4vscp-adapter.h`,
`vscp-can4vscp-adapter.c` included, must see the same values. Set them
for the whole project, on the compiler command line (`-D...`) or in the
project settings, never with a `#define` in front of one `#include`: the
module would then be compiled with the defaults while the application
uses another layout, and `init` would write outside the context.

| Define | Default | Meaning |
|---|---|---|
| `VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE` | 32 | Largest destuffed frame from the host (18-255). A host frame is at most 18 bytes |
| `VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES` | 5 | Most CAN frames in one frame to the host (1-15). Each takes 17 bytes of RAM in the context |

### Callbacks

Fill in a `vscp_can4vscp_adapter_callbacks_t`. Every callback gets the
`pdata` pointer given to `vscp_can4vscp_adapter_init`. Callbacks return
`VSCP_CAN4VSCP_ADAPTER_OK` (0) on success.

| Callback | Required | Purpose |
|---|---|---|
| `serial_read` | no | Read one received byte without waiting; return 1 if there was one. Leave NULL to give bytes with `vscp_can4vscp_adapter_rx_byte` instead |
| `serial_write` | yes | Write one byte (may wait for the transmitter, never for the host) |
| `serial_set_baudrate` | no | Change the baud rate. Called only after the ACK was written successfully: wait until the last bit has left the UART before switching. NULL: baud rate requests are NACKed |
| `can_send` | yes | Queue a CAN frame (extended id) for transmission. Only called in OPEN and LOOPBACK mode |
| `can_receive` | yes | Get a received CAN frame without waiting; return 1 if there was one |
| `can_set_mode` | yes | Put the CAN controller in OPEN, LISTEN (listen only), LOOPBACK or CLOSE mode |
| `can_set_filter` | no | Set a filter or mask; check the index and return an error for a bad one. Put the controller back in its mode afterwards. NULL: filter commands get an error reply |
| `get_timestamp` | no | Time in microseconds for timestamps. NULL: timestamps are zero |
| `timestamp_changed` | no | The host turned timestamps on or off (store the setting if wanted) |
| `set_working_mode` | no | The host asks for another working mode (verbose, VSCP, SLCAN, node). NULL: NACKed |

### Functions

| Function | Purpose |
|---|---|
| `vscp_can4vscp_adapter_init` | Set up a context with the callbacks, the current CAN mode and the timestamp setting |
| `vscp_can4vscp_adapter_process` | Main loop work: read waiting serial bytes (if `serial_read` is set), handle at most one host frame, forward received CAN frames |
| `vscp_can4vscp_adapter_rx_byte` | Give one received byte (when bytes come from a FIFO filled in an interrupt). Handles and answers a complete frame before it returns, so call it from the main loop, not from the interrupt |
| `vscp_can4vscp_adapter_forward_can` | Forward received CAN frames to the host (called by `process`) |
| `vscp_can4vscp_adapter_send_can` | Send one CAN frame to the host, for applications that are handed received frames instead of polling |
| `vscp_can4vscp_adapter_send_error` | Send an ERROR frame |
| `vscp_can4vscp_adapter_set_can_mode` | Tell the module the CAN mode was changed locally |
| `vscp_can4vscp_adapter_crc` | The protocol CRC-8 |

The context also holds statistics the application can read: `cntFrames`,
`cntCrcErrors`, `cntFramingErrors`, `cntCanTx`, `cntCanTxFailed`,
`cntCanRx` and `cntCanRxLost` (frames from the bus that could not be
written to the host because `serial_write` failed).

### Safety

CAN frames from the host are only passed to `can_send` when the module
knows the CAN interface is in OPEN or LOOPBACK mode. Give the real mode at
init (`VSCP_CAN4VSCP_COMMAND_CLOSE` if the interface starts closed) and
call `vscp_can4vscp_adapter_set_can_mode` if it is changed outside the
protocol, so that a listen only interface never transmits.

### Example

A PIC18 with the ECAN controller, received bytes in a FIFO filled by the
UART interrupt. The `ECAN...` functions are Microchip's ECAN driver, as
used by the Frankfurt RS-232 firmware.

```c
#include <xc.h>
#include "ECAN.h"
#include "fifo.h"
#include "vscp-can4vscp-adapter.h"

extern fifo_t serialInputFifo; // Filled by the UART receive interrupt

static int serialWrite(void *pdata, uint8_t c)
{
  while (!PIR1bits.TX1IF)
    ;
  TXREG1 = c;
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

static int setBaudrate(void *pdata, uint8_t code)
{
  while (!TXSTA1bits.TRMT) // Wait until the ACK has left
    ;
  setUartBaudrate(code);    // Application function
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

static int canSend(void *pdata, uint32_t id, uint8_t dlc, const uint8_t *data)
{
  return ECANSendMessage(id, (uint8_t *) data, dlc, ECAN_TX_XTD_FRAME) ? VSCP_CAN4VSCP_ADAPTER_OK
                                                                     : VSCP_CAN4VSCP_ADAPTER_ERROR;
}

static int canReceive(void *pdata, uint32_t *pid, uint8_t *pdlc, uint8_t *data)
{
  ECAN_RX_MSG_FLAGS flags;
  if (!ECANReceiveMessage(pid, data, pdlc, &flags)) {
    return 0;
  }
  return 1;
}

static int canSetMode(void *pdata, uint8_t command)
{
  switch (command) {
    case VSCP_CAN4VSCP_COMMAND_OPEN:     ECANSetOperationMode(ECAN_OP_MODE_NORMAL); break;
    case VSCP_CAN4VSCP_COMMAND_LISTEN:   ECANSetOperationMode(ECAN_OP_MODE_LISTEN); break;
    case VSCP_CAN4VSCP_COMMAND_LOOPBACK: ECANSetOperationMode(ECAN_OP_MODE_LOOP);   break;
    default:                             ECANSetOperationMode(ECAN_INIT_DISABLE);   break;
  }
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

static uint32_t getTimestamp(void *pdata)
{
  return timeMicroseconds(); // Application function
}

static const vscp_can4vscp_adapter_callbacks_t callbacks = {
  .serial_read         = NULL, // Bytes come from the FIFO
  .serial_write        = serialWrite,
  .serial_set_baudrate = setBaudrate,
  .can_send            = canSend,
  .can_receive         = canReceive,
  .can_set_mode        = canSetMode,
  .can_set_filter      = NULL,
  .get_timestamp       = getTimestamp,
  .timestamp_changed   = NULL,
  .set_working_mode    = NULL,
};

static vscp_can4vscp_adapter_t adapter;

void main(void)
{
  uint8_t c;

  init(); // UART, ECAN (in disable mode), timers, interrupts
  vscp_can4vscp_adapter_init(&adapter, &callbacks, NULL, VSCP_CAN4VSCP_COMMAND_CLOSE, 0);

  for (;;) {
    di();
    int got = fifo_read(&serialInputFifo, &c, 1);
    ei();
    if (got) {
      vscp_can4vscp_adapter_rx_byte(&adapter, c);
    }
    vscp_can4vscp_adapter_process(&adapter); // Forwards CAN frames
  }
}
```

---

## Tests

`tests/vscp-can4vscp-adapter-unittest.cpp` runs the module against mock
callbacks: the serial port is two byte queues and the CAN controller two
frame queues. Every frame the module writes is destuffed and its CRC
checked with an independent implementation. The tests cover framing
(noise, restarts, bad escapes, overflows, bad CRCs and sizes), every
command and configuration request, the CAN mode checks (nothing is sent
when closed or listen only), capabilities, single and multi frame
forwarding with and without timestamps, and write failures. They are
part of the normal test build:

```sh
cd tests
cmake -B build
cmake --build build
./build/test --gtest_filter='Can4vscp*'
```
