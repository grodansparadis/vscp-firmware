/*
  vscp-can4vscp-adapter.h

  CAN4VSCP serial protocol, adapter side.

  This module is the microcontroller end of the CAN4VSCP serial protocol:
  the protocol a host (for example the vscpl1drv-can4vscp CANAL driver)
  uses to talk to a serial CAN adapter (for example the Frankfurt RS-232
  module). It decodes the frames the host sends, carries out commands and
  configuration requests, passes CAN frames between the host and the CAN
  bus and sends replies.

  All hardware access is done through callbacks the application provides
  (serial port, CAN controller, timestamps, persistent settings), so the
  module runs on any microcontroller. It uses no dynamic memory and no
  global state; all state is in a vscp_can4vscp_adapter_t context.

  See docs/vscp-can4vscp-adapter.md for a description of the protocol and
  an example.

  The MIT License (MIT)

  Copyright (C) 2000-2026 Ake Hedman and contributors, the VSCP project
  <info@vscp.org>

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#ifndef VSCP_CAN4VSCP_ADAPTER_H
#define VSCP_CAN4VSCP_ADAPTER_H

#include <stdint.h>

#include "vscp-serial.h" /* Frame types, positions, DLE/STX/ETX */

/* ------------------------------------------------------------------------ */
/*                              Configuration                               */
/* ------------------------------------------------------------------------ */

/*
  Both settings change the size and layout of vscp_can4vscp_adapter_t.
  Every file that includes this header, vscp-can4vscp-adapter.c too, must
  see the same values, so set them for the whole project (compiler command
  line or project settings), not in front of one #include.
*/

/*
  Size of the receive buffer for one destuffed frame from the host (header,
  payload and CRC). The largest frame a host sends is a CAN frame with
  eight data bytes (18 bytes); the default leaves room for future commands.
*/
#ifndef VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE
#define VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE 32
#endif

/*
  The most CAN frames the adapter puts in one MULTI_FRAME_CANAL frame to
  the host. The host also sets a limit in its capabilities request; the
  smaller one is used. Each frame takes 17 bytes of RAM in the context.
  Set to 1 to never send multi frames.
*/
#ifndef VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES
#define VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES 5
#endif

/* ------------------------------------------------------------------------ */
/*                          Protocol definitions                            */
/*      (the same values as vscp-can4vscp-serial.h in the vscp project)     */
/* ------------------------------------------------------------------------ */

/* Commands (first payload byte of a COMMAND frame) */
#define VSCP_CAN4VSCP_COMMAND_NOOP 0
#define VSCP_CAN4VSCP_COMMAND_OPEN 1     /* CAN normal mode */
#define VSCP_CAN4VSCP_COMMAND_LISTEN 2   /* CAN listen only mode */
#define VSCP_CAN4VSCP_COMMAND_LOOPBACK 3 /* CAN loopback mode */
#define VSCP_CAN4VSCP_COMMAND_CLOSE 4    /* CAN off */
#define VSCP_CAN4VSCP_COMMAND_SET_FILTER 5
#define VSCP_CAN4VSCP_COMMAND_SET_MASK 6

/* Reply codes (first payload byte of a COMMAND_REPLY frame) */
#define VSCP_CAN4VSCP_REPLY_OK 0
#define VSCP_CAN4VSCP_REPLY_ERROR 1

/* Payload size of SET_FILTER/SET_MASK: command, index, id (4), persistent */
#define VSCP_CAN4VSCP_FILTER_COMMAND_SIZE 7

/* Configuration codes (first payload byte of a CONFIGURE frame) */
#define VSCP_CAN4VSCP_CONFIG_NOOP 0
#define VSCP_CAN4VSCP_CONFIG_MODE 1
#define VSCP_CAN4VSCP_CONFIG_TIMESTAMP 2
#define VSCP_CAN4VSCP_CONFIG_BAUDRATE 3

/* Working modes (VSCP_CAN4VSCP_CONFIG_MODE) */
#define VSCP_CAN4VSCP_MODE_VERBOSE 0
#define VSCP_CAN4VSCP_MODE_VSCP 1
#define VSCP_CAN4VSCP_MODE_SLCAN 2
#define VSCP_CAN4VSCP_MODE_NODE 3
#define VSCP_CAN4VSCP_MODE_MAX 4 /* First invalid mode */

/* Serial baud rate codes (VSCP_CAN4VSCP_CONFIG_BAUDRATE) */
#define VSCP_CAN4VSCP_BAUDRATE_115200 0
#define VSCP_CAN4VSCP_BAUDRATE_128000 1
#define VSCP_CAN4VSCP_BAUDRATE_230400 2
#define VSCP_CAN4VSCP_BAUDRATE_256000 3
#define VSCP_CAN4VSCP_BAUDRATE_460800 4
#define VSCP_CAN4VSCP_BAUDRATE_500000 5
#define VSCP_CAN4VSCP_BAUDRATE_625000 6
#define VSCP_CAN4VSCP_BAUDRATE_921600 7
#define VSCP_CAN4VSCP_BAUDRATE_1000000 8
#define VSCP_CAN4VSCP_BAUDRATE_9600 9
#define VSCP_CAN4VSCP_BAUDRATE_19200 10
#define VSCP_CAN4VSCP_BAUDRATE_38400 11
#define VSCP_CAN4VSCP_BAUDRATE_57600 12
#define VSCP_CAN4VSCP_BAUDRATE_MAX 13 /* First invalid code */

/* Frame header size: type, channel, sequence number, payload size (2) */
#define VSCP_CAN4VSCP_HEADER_SIZE 5

/* ------------------------------------------------------------------------ */
/*                               Return codes                               */
/* ------------------------------------------------------------------------ */

/*
  Callbacks return VSCP_CAN4VSCP_ADAPTER_OK on success and any other value
  on failure. These are the same values as VSCP_ERROR_SUCCESS and
  VSCP_ERROR_ERROR in vscp.h.
*/
#define VSCP_CAN4VSCP_ADAPTER_OK 0
#define VSCP_CAN4VSCP_ADAPTER_ERROR -1

/* Receive states */
#define VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START 0
#define VSCP_CAN4VSCP_ADAPTER_IN_FRAME 1

#ifdef __cplusplus
extern "C" {
#endif

/*!
  Callbacks. The application fills in one of these (it can be const) and
  passes it to vscp_can4vscp_adapter_init. Every callback gets the pdata
  pointer given to vscp_can4vscp_adapter_init. Callbacks marked optional
  can be NULL.
*/
typedef struct vscp_can4vscp_adapter_callbacks {

  /*
    ---------------------------------------------------------------------
                                Serial port
    ---------------------------------------------------------------------
  */

  /*!
    Read one byte from the serial port without waiting. Optional: leave it
    NULL if the received bytes are given to the module with
    vscp_can4vscp_adapter_rx_byte instead (for example from a receive
    FIFO filled by an interrupt).

    @param pdata Application data.
    @param pc Set to the byte read.
    @return 1 if a byte was read, 0 if none was waiting.
  */
  int (*serial_read)(void *pdata, uint8_t *pc);

  /*!
    Write one byte to the serial port. Required. It may wait for room in
    the transmitter, but must not wait for the host.

    @param pdata Application data.
    @param c Byte to write.
    @return VSCP_CAN4VSCP_ADAPTER_OK, anything else on failure (the rest of
      the frame is then not sent).
  */
  int (*serial_write)(void *pdata, uint8_t c);

  /*!
    Change the serial baud rate. Optional: if it is NULL baud rate change
    requests are NACKed.

    It is called after the ACK for the request has been written with
    serial_write, so it must wait until the transmitter has sent the last
    byte (not just until the transmit register is free) before it changes
    the rate. The host switches its own rate when it has the ACK.

    @param pdata Application data.
    @param code VSCP_CAN4VSCP_BAUDRATE_... (always a valid code).
    @return VSCP_CAN4VSCP_ADAPTER_OK.
  */
  int (*serial_set_baudrate)(void *pdata, uint8_t code);

  /*
    ---------------------------------------------------------------------
                                CAN controller
    ---------------------------------------------------------------------
  */

  /*!
    Transmit a CAN frame with an extended id. Required. Only called when
    the CAN interface is open in normal or loopback mode, never when it is
    closed or listen only.

    @param pdata Application data.
    @param id 29 bit CAN id.
    @param dlc Number of data bytes (0-8).
    @param data Data.
    @return VSCP_CAN4VSCP_ADAPTER_OK if the frame was queued for
      transmission (the host gets an ACK), anything else if not (NACK).
  */
  int (*can_send)(void *pdata, uint32_t id, uint8_t dlc, const uint8_t *data);

  /*!
    Get a received CAN frame without waiting. Required.

    @param pdata Application data.
    @param pid Set to the 29 bit CAN id.
    @param pdlc Set to the number of data bytes (0-8).
    @param data Set to the data, room for eight bytes.
    @return 1 if a frame was returned, 0 if none was waiting.
  */
  int (*can_receive)(void *pdata, uint32_t *pid, uint8_t *pdlc, uint8_t *data);

  /*!
    Open or close the CAN interface. Required.

    @param pdata Application data.
    @param command VSCP_CAN4VSCP_COMMAND_OPEN, _LISTEN, _LOOPBACK or _CLOSE.
    @return VSCP_CAN4VSCP_ADAPTER_OK, anything else on failure.
  */
  int (*can_set_mode)(void *pdata, uint8_t command);

  /*!
    Set an acceptance filter or mask. Optional: if it is NULL the commands
    get an error reply.

    The CAN controller normally has to be in configuration mode to change
    filters; the callback must put it back in the mode it was in.

    @param pdata Application data.
    @param command VSCP_CAN4VSCP_COMMAND_SET_FILTER or _SET_MASK.
    @param index Filter or mask number. The callback checks the range.
    @param value Filter or mask value (29 bit id).
    @param bPersistent Non zero if the value should be stored and used
      after a restart.
    @return VSCP_CAN4VSCP_ADAPTER_OK, anything else (bad index) gives an
      error reply.
  */
  int (*can_set_filter)(void *pdata, uint8_t command, uint8_t index, uint32_t value, int bPersistent);

  /*
    ---------------------------------------------------------------------
                                   Other
    ---------------------------------------------------------------------
  */

  /*!
    Get the time for timestamps on CAN frames sent to the host. Optional:
    if it is NULL timestamps are zero.

    @param pdata Application data.
    @return Time in microseconds. It may wrap around.
  */
  uint32_t (*get_timestamp)(void *pdata);

  /*!
    Called when the host turns timestamps on or off, so the application can
    store the setting. Optional.

    @param pdata Application data.
    @param bTimestamp Non zero if timestamps are on.
  */
  void (*timestamp_changed)(void *pdata, int bTimestamp);

  /*!
    Set the working mode of the adapter. Optional: if it is NULL mode
    change requests are NACKed.

    @param pdata Application data.
    @param mode VSCP_CAN4VSCP_MODE_... (always below VSCP_CAN4VSCP_MODE_MAX).
    @return VSCP_CAN4VSCP_ADAPTER_OK (ACK), anything else (NACK).
  */
  int (*set_working_mode)(void *pdata, uint8_t mode);

} vscp_can4vscp_adapter_callbacks_t;

/*!
  Adapter context. Treat it as opaque, except for the statistics, which
  the application can read.
*/
typedef struct vscp_can4vscp_adapter {

  const vscp_can4vscp_adapter_callbacks_t *pcb; /* Callbacks */
  void *pdata;                                  /* Application data */

  /* Receive */
  uint8_t rxbuf[VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE];
  uint8_t rxlen;  /* Bytes in rxbuf */
  uint8_t rxstate; /* VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START or _IN_FRAME */
  uint8_t bDLE;   /* Last byte was a DLE */

  /* Transmit */
  uint8_t txseq; /* Sequence number for frames the adapter starts */
  uint8_t txbuf[VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES * 17];

  /* Settings */
  uint8_t canMode;            /* VSCP_CAN4VSCP_COMMAND_OPEN, _LISTEN, _LOOPBACK, _CLOSE */
  uint8_t bTimestamp;         /* Timestamps on CAN frames to the host */
  uint8_t hostMaxCanalFrames; /* From the host's capabilities request */

  /* Statistics */
  uint32_t cntFrames;        /* Valid frames from the host */
  uint32_t cntCrcErrors;     /* Frames with a bad CRC (NACKed) */
  uint32_t cntFramingErrors; /* Bad escape sequences, overruns, runts */
  uint32_t cntCanTx;         /* CAN frames sent for the host */
  uint32_t cntCanTxFailed;   /* CAN frames that could not be sent */
  uint32_t cntCanRx;         /* CAN frames forwarded to the host */
  uint32_t cntCanRxLost;     /* CAN frames lost because serial_write failed */

} vscp_can4vscp_adapter_t;

/*!
  Initialize an adapter context.

  @param pctx Context.
  @param pcb Callbacks. Must stay valid as long as the context is used.
  @param pdata Application data handed to every callback.
  @param canMode The mode the CAN interface is in now
    (VSCP_CAN4VSCP_COMMAND_OPEN, _LISTEN, _LOOPBACK or _CLOSE). CAN frames
    from the host are only sent in OPEN and LOOPBACK.
  @param bTimestamp Non zero to start with timestamps on.
  @return VSCP_CAN4VSCP_ADAPTER_OK, or VSCP_CAN4VSCP_ADAPTER_ERROR if a
    pointer or a required callback is missing.
*/
int
vscp_can4vscp_adapter_init(vscp_can4vscp_adapter_t *pctx,
                           const vscp_can4vscp_adapter_callbacks_t *pcb,
                           void *pdata,
                           uint8_t canMode,
                           int bTimestamp);

/*!
  Do the work: read the bytes waiting on the serial port (if serial_read is
  set) and handle the frames in them, then forward received CAN frames to
  the host. Call it often from the main loop.

  @param pctx Context.
  @return Number of frames handled and sent, zero if there was nothing to
    do.
*/
int
vscp_can4vscp_adapter_process(vscp_can4vscp_adapter_t *pctx);

/*!
  Give the module one byte received from the host. Use this instead of the
  serial_read callback when the bytes come from somewhere else (for example
  a receive FIFO). A complete frame is handled, and replied to, before the
  function returns, so do not call it from an interrupt.

  @param pctx Context.
  @param c Received byte.
  @return 1 if a complete frame was handled, else 0.
*/
int
vscp_can4vscp_adapter_rx_byte(vscp_can4vscp_adapter_t *pctx, uint8_t c);

/*!
  Forward received CAN frames to the host. Gets frames with can_receive,
  up to the smaller of VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES and the
  host's limit, and sends them in one frame.
  vscp_can4vscp_adapter_process calls this.

  @param pctx Context.
  @return Number of CAN frames sent to the host. Zero if there were none,
    or if serial_write failed: the frames are then lost and counted in
    cntCanRxLost.
*/
int
vscp_can4vscp_adapter_forward_can(vscp_can4vscp_adapter_t *pctx);

/*!
  Send one CAN frame to the host (CANAL or CANAL_TIMESTAMP frame). For
  applications that get CAN frames pushed to them instead of polling with
  can_receive.

  @param pctx Context.
  @param id 29 bit CAN id.
  @param dlc Number of data bytes (0-8).
  @param data Data, can be NULL if dlc is zero.
  @return VSCP_CAN4VSCP_ADAPTER_OK, or an error if the arguments are bad
    or serial_write failed (the frame is then counted in cntCanRxLost).
*/
int
vscp_can4vscp_adapter_send_can(vscp_can4vscp_adapter_t *pctx, uint32_t id, uint8_t dlc, const uint8_t *data);

/*!
  Send an ERROR frame to the host.

  @param pctx Context.
  @param seq Sequence number of the frame the error is about.
  @param errorCode VSCP_SERIAL_DRIVER_ERROR_...
  @return VSCP_CAN4VSCP_ADAPTER_OK, or an error if serial_write failed.
*/
int
vscp_can4vscp_adapter_send_error(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t errorCode);

/*!
  Tell the module the CAN interface mode changed outside the protocol (for
  example from a local user interface).

  @param pctx Context.
  @param canMode VSCP_CAN4VSCP_COMMAND_OPEN, _LISTEN, _LOOPBACK or _CLOSE.
*/
void
vscp_can4vscp_adapter_set_can_mode(vscp_can4vscp_adapter_t *pctx, uint8_t canMode);

/*!
  Compute the CAN4VSCP CRC-8 (polynomial x^8 + x^2 + x + 1, start value
  zero) over a buffer. A destuffed frame is valid if the CRC over all of it,
  CRC byte included, is zero.

  @param crc Start value (zero, or a running CRC).
  @param p Data.
  @param len Number of bytes.
  @return CRC.
*/
uint8_t
vscp_can4vscp_adapter_crc(uint8_t crc, const uint8_t *p, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* VSCP_CAN4VSCP_ADAPTER_H */
