/*
  vscp-can4vscp-adapter.c

  CAN4VSCP serial protocol, adapter side. See vscp-can4vscp-adapter.h and
  docs/vscp-can4vscp-adapter.md.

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

#include <stddef.h>
#include <string.h>

#include "vscp-can4vscp-adapter.h"

#if (VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE < 18) || (VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE > 255)
#error "VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE must be 18 to 255"
#endif

#if (VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES < 1) || (VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES > 15)
#error "VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES must be 1 to 15"
#endif

/* Smallest frame: header and CRC */
#define MIN_FRAME_SIZE (VSCP_CAN4VSCP_HEADER_SIZE + 1)

/* Payload of a received frame */
#define RX_PAYLOAD(pctx) ((pctx)->rxbuf + VSCP_SERIAL_DRIVER_POS_FRAME_PAYLOAD)

/* Write state for one outgoing frame */
typedef struct {
  vscp_can4vscp_adapter_t *pctx;
  uint8_t crc;
  int rv;
} txframe_t;

/* ------------------------------------------------------------------------ */
/*                                   CRC                                    */
/* ------------------------------------------------------------------------ */

static uint8_t
crcByte(uint8_t crc, uint8_t c)
{
  uint8_t i;

  crc ^= c;
  for (i = 0; i < 8; i++) {
    if (crc & 0x80) {
      crc = (uint8_t) ((crc << 1) ^ 0x07);
    }
    else {
      crc = (uint8_t) (crc << 1);
    }
  }

  return crc;
}

uint8_t
vscp_can4vscp_adapter_crc(uint8_t crc, const uint8_t *p, uint16_t len)
{
  uint16_t i;

  if (NULL == p) {
    return crc;
  }

  for (i = 0; i < len; i++) {
    crc = crcByte(crc, p[i]);
  }

  return crc;
}

/* ------------------------------------------------------------------------ */
/*                              Frame writing                               */
/* ------------------------------------------------------------------------ */

static void
txRaw(txframe_t *ptx, uint8_t c)
{
  if (VSCP_CAN4VSCP_ADAPTER_OK == ptx->rv) {
    ptx->rv = ptx->pctx->pcb->serial_write(ptx->pctx->pdata, c);
  }
}

/* Write a byte with DLE stuffing and add it to the CRC */
static void
txByte(txframe_t *ptx, uint8_t c)
{
  ptx->crc = crcByte(ptx->crc, c);
  txRaw(ptx, c);
  if (DLE == c) {
    txRaw(ptx, DLE);
  }
}

static void
txStart(txframe_t *ptx, vscp_can4vscp_adapter_t *pctx, uint8_t type, uint8_t seq, uint16_t sizePayload)
{
  ptx->pctx = pctx;
  ptx->crc  = 0;
  ptx->rv   = VSCP_CAN4VSCP_ADAPTER_OK;

  txRaw(ptx, DLE);
  txRaw(ptx, STX);
  txByte(ptx, type);
  txByte(ptx, 0); /* Channel */
  txByte(ptx, seq);
  txByte(ptx, (uint8_t) (sizePayload >> 8));
  txByte(ptx, (uint8_t) (sizePayload & 0xff));
}

static int
txEnd(txframe_t *ptx)
{
  uint8_t crc = ptx->crc;

  txByte(ptx, crc);
  txRaw(ptx, DLE);
  txRaw(ptx, ETX);

  return ptx->rv;
}

/* Frame with no payload (ACK, NACK) */
static int
sendEmpty(vscp_can4vscp_adapter_t *pctx, uint8_t type, uint8_t seq)
{
  txframe_t tx;

  txStart(&tx, pctx, type, seq, 0);
  return txEnd(&tx);
}

static int
sendCommandReply(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t replyCode, uint8_t command)
{
  txframe_t tx;

  txStart(&tx, pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, seq, 2);
  txByte(&tx, replyCode);
  txByte(&tx, command);
  return txEnd(&tx);
}

static uint32_t
getTimestamp(vscp_can4vscp_adapter_t *pctx)
{
  if (NULL == pctx->pcb->get_timestamp) {
    return 0;
  }

  return pctx->pcb->get_timestamp(pctx->pdata);
}

/* Put one CAN frame in a buffer: id [timestamp] dlc data. Returns length. */
static uint8_t
putCanFrame(vscp_can4vscp_adapter_t *pctx, uint8_t *p, uint32_t id, uint8_t dlc, const uint8_t *data)
{
  uint8_t pos = 0;
  uint8_t i;

  p[pos++] = (uint8_t) ((id >> 24) & 0x1f);
  p[pos++] = (uint8_t) ((id >> 16) & 0xff);
  p[pos++] = (uint8_t) ((id >> 8) & 0xff);
  p[pos++] = (uint8_t) (id & 0xff);

  if (pctx->bTimestamp) {
    uint32_t ts = getTimestamp(pctx);
    p[pos++]    = (uint8_t) ((ts >> 24) & 0xff);
    p[pos++]    = (uint8_t) ((ts >> 16) & 0xff);
    p[pos++]    = (uint8_t) ((ts >> 8) & 0xff);
    p[pos++]    = (uint8_t) (ts & 0xff);
  }

  p[pos++] = dlc;
  for (i = 0; i < dlc; i++) {
    p[pos++] = data[i];
  }

  return pos;
}

/* Send the CAN frames in txbuf to the host */
static int
sendCanBuffer(vscp_can4vscp_adapter_t *pctx, uint8_t count, uint8_t len)
{
  txframe_t tx;
  uint8_t type;
  uint8_t i;

  if (count > 1) {
    type = pctx->bTimestamp ? VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP
                            : VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL;
  }
  else {
    type = pctx->bTimestamp ? VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP : VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL;
  }

  txStart(&tx, pctx, type, pctx->txseq++, len);
  for (i = 0; i < len; i++) {
    txByte(&tx, pctx->txbuf[i]);
  }

  return txEnd(&tx);
}

/* ------------------------------------------------------------------------ */
/*                              Frame handling                              */
/* ------------------------------------------------------------------------ */

/* CAN frame from the host: id (4 bytes) and data, dlc = size - 4 */
static void
handleCanal(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t size)
{
  const uint8_t *p = RX_PAYLOAD(pctx);
  uint32_t id;

  if ((size < 4) || (size > 12)) {
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  /* Never transmit when closed or listen only */
  if ((VSCP_CAN4VSCP_COMMAND_OPEN != pctx->canMode) && (VSCP_CAN4VSCP_COMMAND_LOOPBACK != pctx->canMode)) {
    pctx->cntCanTxFailed++;
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  id = (((uint32_t) p[0] & 0x1f) << 24) | ((uint32_t) p[1] << 16) | ((uint32_t) p[2] << 8) | p[3];

  if (VSCP_CAN4VSCP_ADAPTER_OK == pctx->pcb->can_send(pctx->pdata, id, (uint8_t) (size - 4), p + 4)) {
    pctx->cntCanTx++;
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, seq);
  }
  else {
    pctx->cntCanTxFailed++;
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
  }
}

/* Configuration request: code, value. ACK or NACK. */
static void
handleConfigure(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t size)
{
  const uint8_t *p = RX_PAYLOAD(pctx);
  const vscp_can4vscp_adapter_callbacks_t *pcb = pctx->pcb;
  uint8_t type = VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK;

  if (size < 1) {
    sendEmpty(pctx, type, seq);
    return;
  }

  switch (p[0]) {

    case VSCP_CAN4VSCP_CONFIG_NOOP:
      type = VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK;
      break;

    case VSCP_CAN4VSCP_CONFIG_MODE:
      if ((2 == size) && (p[1] < VSCP_CAN4VSCP_MODE_MAX) && (NULL != pcb->set_working_mode) &&
          (VSCP_CAN4VSCP_ADAPTER_OK == pcb->set_working_mode(pctx->pdata, p[1]))) {
        type = VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK;
      }
      break;

    case VSCP_CAN4VSCP_CONFIG_TIMESTAMP:
      if (2 == size) {
        pctx->bTimestamp = (0 != p[1]);
        if (NULL != pcb->timestamp_changed) {
          pcb->timestamp_changed(pctx->pdata, pctx->bTimestamp);
        }
        type = VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK;
      }
      break;

    case VSCP_CAN4VSCP_CONFIG_BAUDRATE:
      if ((2 == size) && (p[1] < VSCP_CAN4VSCP_BAUDRATE_MAX) && (NULL != pcb->serial_set_baudrate)) {
        /*
          The ACK goes out at the old rate, then the rate is changed. If
          the ACK could not be written the host stays at the old rate, so
          the adapter does too.
        */
        uint8_t code = p[1];
        if (VSCP_CAN4VSCP_ADAPTER_OK == sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, seq)) {
          pcb->serial_set_baudrate(pctx->pdata, code);
        }
        return;
      }
      break;

    default:
      break;
  }

  sendEmpty(pctx, type, seq);
}

/* Command: command code, parameters. Answered with a command reply. */
static void
handleCommand(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t size)
{
  const uint8_t *p = RX_PAYLOAD(pctx);
  const vscp_can4vscp_adapter_callbacks_t *pcb = pctx->pcb;
  uint8_t reply = VSCP_CAN4VSCP_REPLY_ERROR;
  uint8_t command;

  if (size < 1) {
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  command = p[0];

  switch (command) {

    case VSCP_CAN4VSCP_COMMAND_NOOP:
      reply = VSCP_CAN4VSCP_REPLY_OK;
      break;

    case VSCP_CAN4VSCP_COMMAND_OPEN:
    case VSCP_CAN4VSCP_COMMAND_LISTEN:
    case VSCP_CAN4VSCP_COMMAND_LOOPBACK:
    case VSCP_CAN4VSCP_COMMAND_CLOSE:
      if (VSCP_CAN4VSCP_ADAPTER_OK == pcb->can_set_mode(pctx->pdata, command)) {
        pctx->canMode = command;
        reply         = VSCP_CAN4VSCP_REPLY_OK;
      }
      break;

    case VSCP_CAN4VSCP_COMMAND_SET_FILTER:
    case VSCP_CAN4VSCP_COMMAND_SET_MASK:
      if ((size >= VSCP_CAN4VSCP_FILTER_COMMAND_SIZE) && (NULL != pcb->can_set_filter)) {
        uint32_t value = ((uint32_t) p[2] << 24) | ((uint32_t) p[3] << 16) | ((uint32_t) p[4] << 8) | p[5];
        if (VSCP_CAN4VSCP_ADAPTER_OK == pcb->can_set_filter(pctx->pdata, command, p[1], value, (0 != p[6]))) {
          reply = VSCP_CAN4VSCP_REPLY_OK;
        }
      }
      break;

    default:
      /* Unknown command */
      sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
      return;
  }

  sendCommandReply(pctx, seq, reply, command);
}

/* Capabilities request: host limits. Answered with our limits. */
static void
handleCapsRequest(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t size)
{
  txframe_t tx;

  if (size < 2) {
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  /* The most CAN frames the host accepts in one frame */
  pctx->hostMaxCanalFrames = RX_PAYLOAD(pctx)[1];
  if (0 == pctx->hostMaxCanalFrames) {
    pctx->hostMaxCanalFrames = 1;
  }

  /*
    What the adapter accepts from the host: one VSCP event and one CAN
    frame per frame (no multi frames). Two 16 bit values, MSB first.
  */
  txStart(&tx, pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE, seq, VSCP_SERIAL_DRIVER_CAPS_SIZE);
  txByte(&tx, 0);
  txByte(&tx, 1);
  txByte(&tx, 0);
  txByte(&tx, 1);
  txEnd(&tx);
}

/* A complete destuffed frame is in rxbuf */
static void
handleFrame(vscp_can4vscp_adapter_t *pctx)
{
  uint8_t seq;
  uint16_t size;

  if (pctx->rxlen < MIN_FRAME_SIZE) {
    pctx->cntFramingErrors++; /* Too short to answer */
    return;
  }

  seq = pctx->rxbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SEQUENCY];

  if (0 != vscp_can4vscp_adapter_crc(0, pctx->rxbuf, pctx->rxlen)) {
    pctx->cntCrcErrors++;
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  /* The payload size in the header must match what was received */
  size = (uint16_t) (((uint16_t) pctx->rxbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SIZE_PAYLOAD_MSB] << 8) |
                     pctx->rxbuf[VSCP_SERIAL_DRIVER_POS_FRAME_SIZE_PAYLOAD_LSB]);
  if (size != (uint16_t) (pctx->rxlen - MIN_FRAME_SIZE)) {
    pctx->cntFramingErrors++;
    sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
    return;
  }

  pctx->cntFrames++;

  switch (pctx->rxbuf[VSCP_SERIAL_DRIVER_POS_FRAME_TYPE]) {

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP:
      sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, seq);
      break;

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL:
      handleCanal(pctx, seq, (uint8_t) size);
      break;

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE:
      handleConfigure(pctx, seq, (uint8_t) size);
      break;

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST:
      handleCapsRequest(pctx, seq, (uint8_t) size);
      break;

    case VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND:
      handleCommand(pctx, seq, (uint8_t) size);
      break;

    /* Known, but not supported by a CAN adapter */
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_VSCP_EVENT:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_POLL:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NO_EVENT:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_VSCP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_VSCP_EVENT_TIMESTAMP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_VSCP_TIMESTAMP:
      sendEmpty(pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, seq);
      break;

    /* Replies from the host are never answered */
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_SENT_ACK:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_SENT_NACK:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY:
    case VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE:
      break;

    default:
      vscp_can4vscp_adapter_send_error(pctx, seq, VSCP_SERIAL_DRIVER_ERROR_UNKNOWN_OPERATION);
      break;
  }
}

/* ------------------------------------------------------------------------ */
/*                                Public API                                */
/* ------------------------------------------------------------------------ */

int
vscp_can4vscp_adapter_init(vscp_can4vscp_adapter_t *pctx,
                           const vscp_can4vscp_adapter_callbacks_t *pcb,
                           void *pdata,
                           uint8_t canMode,
                           int bTimestamp)
{
  if ((NULL == pctx) || (NULL == pcb) || (NULL == pcb->serial_write) || (NULL == pcb->can_send) ||
      (NULL == pcb->can_receive) || (NULL == pcb->can_set_mode)) {
    return VSCP_CAN4VSCP_ADAPTER_ERROR;
  }

  memset(pctx, 0, sizeof(vscp_can4vscp_adapter_t));
  pctx->pcb                = pcb;
  pctx->pdata              = pdata;
  pctx->rxstate            = VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START;
  pctx->canMode            = canMode;
  pctx->bTimestamp         = (0 != bTimestamp);
  pctx->hostMaxCanalFrames = 1; /* Until the host says otherwise */

  return VSCP_CAN4VSCP_ADAPTER_OK;
}

int
vscp_can4vscp_adapter_rx_byte(vscp_can4vscp_adapter_t *pctx, uint8_t c)
{
  if (NULL == pctx) {
    return 0;
  }

  if (VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START == pctx->rxstate) {
    if (pctx->bDLE && (STX == c)) {
      pctx->bDLE    = 0;
      pctx->rxlen   = 0;
      pctx->rxstate = VSCP_CAN4VSCP_ADAPTER_IN_FRAME;
    }
    else {
      pctx->bDLE = (DLE == c); /* A DLE may start a frame, the rest is noise */
    }
    return 0;
  }

  /* In a frame */
  if (!pctx->bDLE) {
    if (DLE == c) {
      pctx->bDLE = 1;
      return 0;
    }
  }
  else {
    pctx->bDLE = 0;

    if (ETX == c) {
      pctx->rxstate = VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START;
      handleFrame(pctx);
      return 1;
    }

    if (STX == c) {
      /* New frame before the old one ended */
      pctx->rxlen = 0;
      pctx->cntFramingErrors++;
      return 0;
    }

    if (DLE != c) {
      /* Bad escape sequence: drop the frame */
      pctx->rxstate = VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START;
      pctx->cntFramingErrors++;
      return 0;
    }

    /* DLE DLE is a data byte */
  }

  if (pctx->rxlen >= VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE) {
    /* Too long for us: drop it */
    pctx->rxstate = VSCP_CAN4VSCP_ADAPTER_WAIT_FOR_START;
    pctx->cntFramingErrors++;
    return 0;
  }

  pctx->rxbuf[pctx->rxlen++] = c;
  return 0;
}

int
vscp_can4vscp_adapter_forward_can(vscp_can4vscp_adapter_t *pctx)
{
  uint8_t max;
  uint8_t count = 0;
  uint8_t len   = 0;
  uint32_t id;
  uint8_t dlc;
  uint8_t data[8];

  if (NULL == pctx) {
    return 0;
  }

  max = pctx->hostMaxCanalFrames;
  if (max > VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES) {
    max = VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES;
  }

  while ((count < max) && pctx->pcb->can_receive(pctx->pdata, &id, &dlc, data)) {
    if (dlc > 8) {
      dlc = 8;
    }
    len += putCanFrame(pctx, pctx->txbuf + len, id, dlc, data);
    count++;
  }

  if (0 == count) {
    return 0;
  }

  if (VSCP_CAN4VSCP_ADAPTER_OK != sendCanBuffer(pctx, count, len)) {
    pctx->cntCanRxLost += count;
    return 0;
  }

  pctx->cntCanRx += count;
  return count;
}

int
vscp_can4vscp_adapter_send_can(vscp_can4vscp_adapter_t *pctx, uint32_t id, uint8_t dlc, const uint8_t *data)
{
  uint8_t len;

  if ((NULL == pctx) || (dlc > 8) || ((NULL == data) && (0 != dlc))) {
    return VSCP_CAN4VSCP_ADAPTER_ERROR;
  }

  len = putCanFrame(pctx, pctx->txbuf, id, dlc, data);
  if (VSCP_CAN4VSCP_ADAPTER_OK != sendCanBuffer(pctx, 1, len)) {
    pctx->cntCanRxLost++;
    return VSCP_CAN4VSCP_ADAPTER_ERROR;
  }

  pctx->cntCanRx++;
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

int
vscp_can4vscp_adapter_send_error(vscp_can4vscp_adapter_t *pctx, uint8_t seq, uint8_t errorCode)
{
  txframe_t tx;

  if (NULL == pctx) {
    return VSCP_CAN4VSCP_ADAPTER_ERROR;
  }

  txStart(&tx, pctx, VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR, seq, 1);
  txByte(&tx, errorCode);
  return txEnd(&tx);
}

int
vscp_can4vscp_adapter_process(vscp_can4vscp_adapter_t *pctx)
{
  int cnt = 0;
  uint8_t c;

  if (NULL == pctx) {
    return 0;
  }

  /* Handle at most one frame from the host per call */
  if (NULL != pctx->pcb->serial_read) {
    while (pctx->pcb->serial_read(pctx->pdata, &c)) {
      if (vscp_can4vscp_adapter_rx_byte(pctx, c)) {
        cnt++;
        break;
      }
    }
  }

  return cnt + vscp_can4vscp_adapter_forward_can(pctx);
}

void
vscp_can4vscp_adapter_set_can_mode(vscp_can4vscp_adapter_t *pctx, uint8_t canMode)
{
  if (NULL != pctx) {
    pctx->canMode = canMode;
  }
}
