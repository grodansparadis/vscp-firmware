///////////////////////////////////////////////////////////////////////////////
// vscp-can4vscp-adapter-unittest.cpp
//
// Unit tests for the adapter side of the CAN4VSCP serial protocol
// (src/vscp-can4vscp-adapter.c). The callbacks are mocks: the serial port
// is two byte queues and the CAN controller two frame queues. Frames the
// adapter writes are destuffed and checked with an independent CRC.
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors, the VSCP project
// <info@vscp.org>
//

#include <gtest/gtest.h>

#include <cstring>
#include <deque>
#include <vector>

#include "vscp-can4vscp-adapter.h"

namespace {

// Reference CRC-8, polynomial 0x07, start value 0
uint8_t
refCrc(const std::vector<uint8_t> &data)
{
  uint8_t crc = 0;
  for (uint8_t b : data) {
    crc ^= b;
    for (int i = 0; i < 8; i++) {
      crc = (crc & 0x80) ? (uint8_t) ((crc << 1) ^ 0x07) : (uint8_t) (crc << 1);
    }
  }
  return crc;
}

// A frame from the host, byte stuffed, with a valid CRC unless told not to
std::vector<uint8_t>
hostFrame(uint8_t type, uint8_t seq, const std::vector<uint8_t> &payload, bool badCrc = false, int sizeOverride = -1)
{
  uint16_t size             = (sizeOverride < 0) ? (uint16_t) payload.size() : (uint16_t) sizeOverride;
  std::vector<uint8_t> body = { type, 0, seq, (uint8_t) (size >> 8), (uint8_t) (size & 0xff) };
  body.insert(body.end(), payload.begin(), payload.end());
  body.push_back((uint8_t) (refCrc(body) ^ (badCrc ? 0x55 : 0)));

  std::vector<uint8_t> out = { DLE, STX };
  for (uint8_t b : body) {
    out.push_back(b);
    if (DLE == b) {
      out.push_back(DLE);
    }
  }
  out.push_back(DLE);
  out.push_back(ETX);
  return out;
}

// A destuffed frame written by the adapter
struct Frame {
  uint8_t type;
  uint8_t channel;
  uint8_t seq;
  uint16_t size;
  std::vector<uint8_t> payload;
};

struct CanFrame {
  uint32_t id;
  uint8_t dlc;
  uint8_t data[8];
};

// Mock hardware
struct Mock {
  std::deque<uint8_t> serialIn;   // Bytes from the host
  std::vector<uint8_t> serialOut; // Bytes to the host
  std::deque<CanFrame> canIn;     // Frames on the bus, for can_receive
  std::vector<CanFrame> canOut;   // Frames sent with can_send

  int canSendResult       = VSCP_CAN4VSCP_ADAPTER_OK;
  int canSetModeResult    = VSCP_CAN4VSCP_ADAPTER_OK;
  int setFilterResult     = VSCP_CAN4VSCP_ADAPTER_OK;
  int setWorkingModeResult = VSCP_CAN4VSCP_ADAPTER_OK;
  int writeFailAfter      = -1; // Fail serial_write after this many bytes

  std::vector<uint8_t> canModes;
  struct Filter {
    uint8_t command;
    uint8_t index;
    uint32_t value;
    int bPersistent;
  };
  std::vector<Filter> filters;
  std::vector<uint8_t> workingModes;
  std::vector<int> timestampChanges;
  std::vector<uint8_t> baudrates;
  size_t outLenAtBaudrateChange = 0;
  uint32_t timestamp            = 0x01020304;
};

int
cbSerialRead(void *pdata, uint8_t *pc)
{
  Mock *m = (Mock *) pdata;
  if (m->serialIn.empty()) {
    return 0;
  }
  *pc = m->serialIn.front();
  m->serialIn.pop_front();
  return 1;
}

int
cbSerialWrite(void *pdata, uint8_t c)
{
  Mock *m = (Mock *) pdata;
  if ((m->writeFailAfter >= 0) && ((int) m->serialOut.size() >= m->writeFailAfter)) {
    return VSCP_CAN4VSCP_ADAPTER_ERROR;
  }
  m->serialOut.push_back(c);
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

int
cbSetBaudrate(void *pdata, uint8_t code)
{
  Mock *m = (Mock *) pdata;
  m->baudrates.push_back(code);
  m->outLenAtBaudrateChange = m->serialOut.size();
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

int
cbCanSend(void *pdata, uint32_t id, uint8_t dlc, const uint8_t *data)
{
  Mock *m = (Mock *) pdata;
  if (VSCP_CAN4VSCP_ADAPTER_OK != m->canSendResult) {
    return m->canSendResult;
  }
  CanFrame f;
  memset(&f, 0, sizeof(f));
  f.id  = id;
  f.dlc = dlc;
  memcpy(f.data, data, dlc);
  m->canOut.push_back(f);
  return VSCP_CAN4VSCP_ADAPTER_OK;
}

int
cbCanReceive(void *pdata, uint32_t *pid, uint8_t *pdlc, uint8_t *data)
{
  Mock *m = (Mock *) pdata;
  if (m->canIn.empty()) {
    return 0;
  }
  CanFrame f = m->canIn.front();
  m->canIn.pop_front();
  *pid  = f.id;
  *pdlc = f.dlc;
  memcpy(data, f.data, f.dlc);
  return 1;
}

int
cbCanSetMode(void *pdata, uint8_t command)
{
  Mock *m = (Mock *) pdata;
  m->canModes.push_back(command);
  return m->canSetModeResult;
}

int
cbCanSetFilter(void *pdata, uint8_t command, uint8_t index, uint32_t value, int bPersistent)
{
  Mock *m = (Mock *) pdata;
  m->filters.push_back({ command, index, value, bPersistent });
  return m->setFilterResult;
}

uint32_t
cbGetTimestamp(void *pdata)
{
  return ((Mock *) pdata)->timestamp;
}

void
cbTimestampChanged(void *pdata, int bTimestamp)
{
  ((Mock *) pdata)->timestampChanges.push_back(bTimestamp);
}

int
cbSetWorkingMode(void *pdata, uint8_t mode)
{
  Mock *m = (Mock *) pdata;
  m->workingModes.push_back(mode);
  return m->setWorkingModeResult;
}

const vscp_can4vscp_adapter_callbacks_t allCallbacks = {
  cbSerialRead,   cbSerialWrite,  cbSetBaudrate,      cbCanSend,       cbCanReceive,
  cbCanSetMode,   cbCanSetFilter, cbGetTimestamp,     cbTimestampChanged, cbSetWorkingMode,
};

// Only the required callbacks
const vscp_can4vscp_adapter_callbacks_t minimalCallbacks = {
  NULL, cbSerialWrite, NULL, cbCanSend, cbCanReceive, cbCanSetMode, NULL, NULL, NULL, NULL,
};

class Can4vscpAdapter : public ::testing::Test {
protected:
  Mock mock;
  vscp_can4vscp_adapter_t ctx;

  void SetUp() override { init(&allCallbacks, VSCP_CAN4VSCP_COMMAND_CLOSE); }

  void init(const vscp_can4vscp_adapter_callbacks_t *pcb, uint8_t canMode, int bTimestamp = 0)
  {
    ASSERT_EQ(VSCP_CAN4VSCP_ADAPTER_OK, vscp_can4vscp_adapter_init(&ctx, pcb, &mock, canMode, bTimestamp));
  }

  // Feed bytes with vscp_can4vscp_adapter_rx_byte, return frames handled
  int feed(const std::vector<uint8_t> &bytes)
  {
    int n = 0;
    for (uint8_t c : bytes) {
      n += vscp_can4vscp_adapter_rx_byte(&ctx, c);
    }
    return n;
  }

  // Destuff everything written so far, check each CRC, clear the output
  std::vector<Frame> output()
  {
    std::vector<Frame> frames;
    std::vector<uint8_t> cur;
    bool inFrame = false;
    const std::vector<uint8_t> &out = mock.serialOut;

    for (size_t i = 0; i < out.size(); i++) {
      if (DLE == out[i]) {
        EXPECT_LT(i + 1, out.size()) << "DLE at end of output";
        if (i + 1 >= out.size()) {
          break;
        }
        uint8_t next = out[++i];
        if (STX == next) {
          EXPECT_FALSE(inFrame) << "DLE STX inside a frame";
          inFrame = true;
          cur.clear();
        }
        else if (ETX == next) {
          EXPECT_TRUE(inFrame);
          inFrame = false;
          EXPECT_GE(cur.size(), 6u);
          if (cur.size() < 6) {
            continue;
          }
          EXPECT_EQ(0, refCrc(cur)) << "bad CRC in output frame";
          Frame f;
          f.type    = cur[0];
          f.channel = cur[1];
          f.seq     = cur[2];
          f.size    = (uint16_t) ((cur[3] << 8) | cur[4]);
          f.payload.assign(cur.begin() + 5, cur.end() - 1);
          EXPECT_EQ(f.size, f.payload.size());
          frames.push_back(f);
        }
        else {
          EXPECT_EQ(DLE, next) << "bad escape in output";
          cur.push_back(DLE);
        }
      }
      else {
        EXPECT_TRUE(inFrame) << "byte outside a frame";
        cur.push_back(out[i]);
      }
    }

    EXPECT_FALSE(inFrame) << "unterminated frame in output";
    mock.serialOut.clear();
    return frames;
  }

  // Send one frame and return the single reply
  Frame request(uint8_t type, uint8_t seq, const std::vector<uint8_t> &payload)
  {
    EXPECT_EQ(1, feed(hostFrame(type, seq, payload)));
    std::vector<Frame> frames = output();
    EXPECT_EQ(1u, frames.size());
    return frames.empty() ? Frame{} : frames[0];
  }

  void expectAck(const Frame &f, uint8_t seq, uint8_t type = VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK)
  {
    EXPECT_EQ(type, f.type);
    EXPECT_EQ(0, f.channel);
    EXPECT_EQ(seq, f.seq);
    EXPECT_EQ(0u, f.payload.size());
  }

  void expectReply(const Frame &f, uint8_t seq, uint8_t reply, uint8_t command)
  {
    EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND_REPLY, f.type);
    EXPECT_EQ(seq, f.seq);
    ASSERT_EQ(2u, f.payload.size());
    EXPECT_EQ(reply, f.payload[0]);
    EXPECT_EQ(command, f.payload[1]);
  }

  void open() { request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 0, { VSCP_CAN4VSCP_COMMAND_OPEN }); }

  void queueCan(uint32_t id, const std::vector<uint8_t> &data)
  {
    CanFrame f;
    memset(&f, 0, sizeof(f));
    f.id  = id;
    f.dlc = (uint8_t) data.size();
    memcpy(f.data, data.data(), data.size());
    mock.canIn.push_back(f);
  }
};

} // namespace

//-----------------------------------------------------------------------------
// Setup and CRC
//-----------------------------------------------------------------------------

TEST(Can4vscpAdapterInit, RejectsMissingCallbacks)
{
  vscp_can4vscp_adapter_t ctx;
  Mock mock;
  vscp_can4vscp_adapter_callbacks_t cb = minimalCallbacks;

  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_OK, vscp_can4vscp_adapter_init(&ctx, &cb, &mock, 0, 0));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(NULL, &cb, &mock, 0, 0));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(&ctx, NULL, &mock, 0, 0));

  cb              = minimalCallbacks;
  cb.serial_write = NULL;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(&ctx, &cb, &mock, 0, 0));
  cb          = minimalCallbacks;
  cb.can_send = NULL;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(&ctx, &cb, &mock, 0, 0));
  cb             = minimalCallbacks;
  cb.can_receive = NULL;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(&ctx, &cb, &mock, 0, 0));
  cb              = minimalCallbacks;
  cb.can_set_mode = NULL;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_init(&ctx, &cb, &mock, 0, 0));
}

TEST(Can4vscpAdapterCrc, MatchesReference)
{
  std::vector<uint8_t> data = { 0xFB, 0x00, 0x05, 0x00, 0x00, 0x10, 0xFF };
  uint8_t crc               = vscp_can4vscp_adapter_crc(0, data.data(), (uint16_t) data.size());
  EXPECT_EQ(refCrc(data), crc);

  // Frame plus its CRC gives zero
  data.push_back(crc);
  EXPECT_EQ(0, vscp_can4vscp_adapter_crc(0, data.data(), (uint16_t) data.size()));

  // Running CRC
  uint8_t part = vscp_can4vscp_adapter_crc(0, data.data(), 3);
  EXPECT_EQ(0, vscp_can4vscp_adapter_crc(part, data.data() + 3, (uint16_t) (data.size() - 3)));
}

//-----------------------------------------------------------------------------
// Framing
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, NoopIsAcked)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 42, {}), 42);
  EXPECT_EQ(1u, ctx.cntFrames);
}

TEST_F(Can4vscpAdapter, SequenceNumberDleIsEscapedBothWays)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, DLE, {}), DLE);
}

TEST_F(Can4vscpAdapter, BadCrcIsNacked)
{
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 7, {}, true)));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  expectAck(frames[0], 7, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_EQ(1u, ctx.cntCrcErrors);
  EXPECT_EQ(0u, ctx.cntFrames);
}

TEST_F(Can4vscpAdapter, SizeMismatchIsNacked)
{
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 7, { 1, 2 }, false, 3)));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  expectAck(frames[0], 7, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_EQ(1u, ctx.cntFramingErrors);
}

TEST_F(Can4vscpAdapter, RuntFrameIsIgnored)
{
  EXPECT_EQ(1, feed({ DLE, STX, 0, 0, 1, DLE, ETX }));
  EXPECT_TRUE(output().empty());
  EXPECT_EQ(1u, ctx.cntFramingErrors);
}

TEST_F(Can4vscpAdapter, NoiseBeforeFrameIsSkipped)
{
  std::vector<uint8_t> stream = { 0x41, ETX, STX, DLE, 0x00, DLE, DLE };
  auto frame                  = hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 3, {});
  stream.insert(stream.end(), frame.begin(), frame.end());
  EXPECT_EQ(1, feed(stream));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  expectAck(frames[0], 3);
}

TEST_F(Can4vscpAdapter, DleStxRestartsFrame)
{
  std::vector<uint8_t> stream = { DLE, STX, 1, 2, 3 };
  auto frame                  = hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 4, {});
  stream.insert(stream.end(), frame.begin(), frame.end());
  EXPECT_EQ(1, feed(stream));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  expectAck(frames[0], 4);
  EXPECT_EQ(1u, ctx.cntFramingErrors);
}

TEST_F(Can4vscpAdapter, BadEscapeDropsFrame)
{
  EXPECT_EQ(0, feed({ DLE, STX, 0, 0, 1, DLE, 0x41, 0, 0, 0, DLE, ETX }));
  EXPECT_TRUE(output().empty());
  EXPECT_EQ(1u, ctx.cntFramingErrors);

  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 5, {}), 5);
}

TEST_F(Can4vscpAdapter, TooLongFrameIsDropped)
{
  std::vector<uint8_t> payload(VSCP_CAN4VSCP_ADAPTER_RX_BUFFER_SIZE, 0x55);
  EXPECT_EQ(0, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, payload)));
  EXPECT_TRUE(output().empty());
  EXPECT_EQ(1u, ctx.cntFramingErrors);

  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 2, {}), 2);
}

TEST_F(Can4vscpAdapter, UnknownFrameTypeGivesErrorFrame)
{
  Frame f = request(100, 9, {});
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR, f.type);
  EXPECT_EQ(9, f.seq);
  ASSERT_EQ(1u, f.payload.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_ERROR_UNKNOWN_OPERATION, f.payload[0]);
}

TEST_F(Can4vscpAdapter, UnsupportedFrameTypesAreNacked)
{
  const uint8_t types[] = { VSCP_SERIAL_DRIVER_FRAME_TYPE_VSCP_EVENT,
                            VSCP_SERIAL_DRIVER_FRAME_TYPE_POLL,
                            VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL,
                            VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_VSCP,
                            VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP };
  for (uint8_t type : types) {
    expectAck(request(type, type, { 0, 0, 0, 1, 0 }), type, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  }
}

TEST_F(Can4vscpAdapter, RepliesFromHostAreNotAnswered)
{
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ACK, 1, {})));
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK, 2, {})));
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR, 3, { 1 })));
  EXPECT_TRUE(output().empty());
}

TEST_F(Can4vscpAdapter, WriteFailureStopsFrame)
{
  mock.writeFailAfter = 4;
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 1, {})));
  EXPECT_EQ(4u, mock.serialOut.size()); // Nothing written after the failure
  mock.serialOut.clear();
  mock.writeFailAfter = 0;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_error(&ctx, 1, 1));
  EXPECT_TRUE(mock.serialOut.empty());
}

//-----------------------------------------------------------------------------
// CAN frames from the host
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, CanFrameNackedWhenClosed)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 0, 0, 1, 2, 0xAA }),
            1,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_TRUE(mock.canOut.empty());
  EXPECT_EQ(1u, ctx.cntCanTxFailed);
}

TEST_F(Can4vscpAdapter, CanFrameNeverSentInListenOnly)
{
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { VSCP_CAN4VSCP_COMMAND_LISTEN }),
              1,
              VSCP_CAN4VSCP_REPLY_OK,
              VSCP_CAN4VSCP_COMMAND_LISTEN);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 2, { 0, 0, 1, 2 }), 2, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_TRUE(mock.canOut.empty());
}

TEST_F(Can4vscpAdapter, CanFrameSentWhenOpen)
{
  open();
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 2, { 0xFF, 0x12, DLE, 0x56, 1, 2, DLE, 4, 5, 6, 7, 8 }), 2);
  ASSERT_EQ(1u, mock.canOut.size());
  EXPECT_EQ(0x1F121056u, mock.canOut[0].id);
  EXPECT_EQ(8, mock.canOut[0].dlc);
  EXPECT_EQ(DLE, mock.canOut[0].data[2]);
  EXPECT_EQ(8, mock.canOut[0].data[7]);
  EXPECT_EQ(1u, ctx.cntCanTx);
}

TEST_F(Can4vscpAdapter, CanFrameWithoutDataInLoopback)
{
  request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { VSCP_CAN4VSCP_COMMAND_LOOPBACK });
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 2, { 0, 0, 0, 1 }), 2);
  ASSERT_EQ(1u, mock.canOut.size());
  EXPECT_EQ(0, mock.canOut[0].dlc);
}

TEST_F(Can4vscpAdapter, CanFrameSendFailureIsNacked)
{
  open();
  mock.canSendResult = VSCP_CAN4VSCP_ADAPTER_ERROR;
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 2, { 0, 0, 0, 1 }), 2, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_EQ(1u, ctx.cntCanTxFailed);
}

TEST_F(Can4vscpAdapter, CanFrameBadSizeIsNacked)
{
  open();
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 2, { 0, 0, 1 }), 2, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 3, std::vector<uint8_t>(13, 0)),
            3,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_TRUE(mock.canOut.empty());
}

//-----------------------------------------------------------------------------
// Commands
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, CommandNoop)
{
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 8, { VSCP_CAN4VSCP_COMMAND_NOOP }),
              8,
              VSCP_CAN4VSCP_REPLY_OK,
              VSCP_CAN4VSCP_COMMAND_NOOP);
}

TEST_F(Can4vscpAdapter, CommandsSetCanMode)
{
  const uint8_t commands[] = { VSCP_CAN4VSCP_COMMAND_OPEN,
                               VSCP_CAN4VSCP_COMMAND_LISTEN,
                               VSCP_CAN4VSCP_COMMAND_LOOPBACK,
                               VSCP_CAN4VSCP_COMMAND_CLOSE };
  for (uint8_t cmd : commands) {
    expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, cmd, { cmd }), cmd, VSCP_CAN4VSCP_REPLY_OK, cmd);
    EXPECT_EQ(cmd, ctx.canMode);
  }
  EXPECT_EQ(std::vector<uint8_t>(commands, commands + 4), mock.canModes);
}

TEST_F(Can4vscpAdapter, CommandSetModeFailure)
{
  mock.canSetModeResult = VSCP_CAN4VSCP_ADAPTER_ERROR;
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { VSCP_CAN4VSCP_COMMAND_OPEN }),
              1,
              VSCP_CAN4VSCP_REPLY_ERROR,
              VSCP_CAN4VSCP_COMMAND_OPEN);
  EXPECT_EQ(VSCP_CAN4VSCP_COMMAND_CLOSE, ctx.canMode);
}

TEST_F(Can4vscpAdapter, UnknownCommandIsNacked)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { 99 }), 1, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 2, {}), 2, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

TEST_F(Can4vscpAdapter, SetFilterAndMask)
{
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { VSCP_CAN4VSCP_COMMAND_SET_FILTER, 3, 0x01, 0x02, 0x03, 0x04, 1 }),
              1,
              VSCP_CAN4VSCP_REPLY_OK,
              VSCP_CAN4VSCP_COMMAND_SET_FILTER);
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 2, { VSCP_CAN4VSCP_COMMAND_SET_MASK, 1, 0x1F, 0xFF, 0xFF, 0xFF, 0 }),
              2,
              VSCP_CAN4VSCP_REPLY_OK,
              VSCP_CAN4VSCP_COMMAND_SET_MASK);

  ASSERT_EQ(2u, mock.filters.size());
  EXPECT_EQ(VSCP_CAN4VSCP_COMMAND_SET_FILTER, mock.filters[0].command);
  EXPECT_EQ(3, mock.filters[0].index);
  EXPECT_EQ(0x01020304u, mock.filters[0].value);
  EXPECT_NE(0, mock.filters[0].bPersistent);
  EXPECT_EQ(VSCP_CAN4VSCP_COMMAND_SET_MASK, mock.filters[1].command);
  EXPECT_EQ(0x1FFFFFFFu, mock.filters[1].value);
  EXPECT_EQ(0, mock.filters[1].bPersistent);
}

TEST_F(Can4vscpAdapter, SetFilterErrors)
{
  // Too short
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 1, { VSCP_CAN4VSCP_COMMAND_SET_FILTER, 3, 1, 2, 3, 4 }),
              1,
              VSCP_CAN4VSCP_REPLY_ERROR,
              VSCP_CAN4VSCP_COMMAND_SET_FILTER);
  EXPECT_TRUE(mock.filters.empty());

  // Rejected by the callback (bad index)
  mock.setFilterResult = VSCP_CAN4VSCP_ADAPTER_ERROR;
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 2, { VSCP_CAN4VSCP_COMMAND_SET_MASK, 9, 0, 0, 0, 0, 0 }),
              2,
              VSCP_CAN4VSCP_REPLY_ERROR,
              VSCP_CAN4VSCP_COMMAND_SET_MASK);

  // No callback
  init(&minimalCallbacks, VSCP_CAN4VSCP_COMMAND_CLOSE);
  expectReply(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_COMMAND, 3, { VSCP_CAN4VSCP_COMMAND_SET_FILTER, 0, 0, 0, 0, 0, 0 }),
              3,
              VSCP_CAN4VSCP_REPLY_ERROR,
              VSCP_CAN4VSCP_COMMAND_SET_FILTER);
}

//-----------------------------------------------------------------------------
// Configuration
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, ConfigNoop)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_NOOP }), 1);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 2, {}), 2, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 3, { 99, 0 }), 3, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

TEST_F(Can4vscpAdapter, ConfigWorkingMode)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_MODE, VSCP_CAN4VSCP_MODE_SLCAN }), 1);
  EXPECT_EQ(std::vector<uint8_t>{ VSCP_CAN4VSCP_MODE_SLCAN }, mock.workingModes);

  // Invalid mode, wrong size, rejected
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 2, { VSCP_CAN4VSCP_CONFIG_MODE, VSCP_CAN4VSCP_MODE_MAX }),
            2,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 3, { VSCP_CAN4VSCP_CONFIG_MODE }),
            3,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  mock.setWorkingModeResult = VSCP_CAN4VSCP_ADAPTER_ERROR;
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 4, { VSCP_CAN4VSCP_CONFIG_MODE, 0 }),
            4,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_EQ(2u, mock.workingModes.size());

  // No callback
  init(&minimalCallbacks, VSCP_CAN4VSCP_COMMAND_CLOSE);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 5, { VSCP_CAN4VSCP_CONFIG_MODE, 0 }),
            5,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

TEST_F(Can4vscpAdapter, ConfigTimestamp)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_TIMESTAMP, 1 }), 1);
  EXPECT_EQ(1, ctx.bTimestamp);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 2, { VSCP_CAN4VSCP_CONFIG_TIMESTAMP, 0 }), 2);
  EXPECT_EQ(0, ctx.bTimestamp);
  EXPECT_EQ((std::vector<int>{ 1, 0 }), mock.timestampChanges);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 3, { VSCP_CAN4VSCP_CONFIG_TIMESTAMP }),
            3,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

TEST_F(Can4vscpAdapter, ConfigBaudrateAcksBeforeChange)
{
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, VSCP_CAN4VSCP_BAUDRATE_460800 })));
  ASSERT_EQ(std::vector<uint8_t>{ VSCP_CAN4VSCP_BAUDRATE_460800 }, mock.baudrates);
  EXPECT_EQ(mock.serialOut.size(), mock.outLenAtBaudrateChange); // The whole ACK was written first
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  expectAck(frames[0], 1);
}

TEST_F(Can4vscpAdapter, ConfigBaudrateKeptIfAckFails)
{
  // The host never sees the ACK and stays at the old rate, so must we
  mock.writeFailAfter = 3;
  EXPECT_EQ(1, feed(hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, VSCP_CAN4VSCP_BAUDRATE_460800 })));
  EXPECT_TRUE(mock.baudrates.empty());
}

TEST_F(Can4vscpAdapter, ConfigBaudrateErrors)
{
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 1, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, VSCP_CAN4VSCP_BAUDRATE_MAX }),
            1,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 2, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, 0, 0 }),
            2,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
  EXPECT_TRUE(mock.baudrates.empty());

  init(&minimalCallbacks, VSCP_CAN4VSCP_COMMAND_CLOSE);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CONFIGURE, 3, { VSCP_CAN4VSCP_CONFIG_BAUDRATE, 0 }),
            3,
            VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

//-----------------------------------------------------------------------------
// Capabilities
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, CapsRequest)
{
  Frame f = request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 17, { 1, 10 });
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_RESPONSE, f.type);
  EXPECT_EQ(17, f.seq);
  EXPECT_EQ((std::vector<uint8_t>{ 0, 1, 0, 1 }), f.payload);
  EXPECT_EQ(10, ctx.hostMaxCanalFrames);

  request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 18, { 1, 0 });
  EXPECT_EQ(1, ctx.hostMaxCanalFrames); // Zero means one

  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 19, { 1 }), 19, VSCP_SERIAL_DRIVER_FRAME_TYPE_NACK);
}

//-----------------------------------------------------------------------------
// CAN frames to the host
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, ForwardSingleFrames)
{
  queueCan(0x0C0A0B01, { 1, 2, 3 });
  queueCan(0x00000010, {});
  EXPECT_EQ(1, vscp_can4vscp_adapter_forward_can(&ctx));
  EXPECT_EQ(1, vscp_can4vscp_adapter_forward_can(&ctx));
  EXPECT_EQ(0, vscp_can4vscp_adapter_forward_can(&ctx));

  auto frames = output();
  ASSERT_EQ(2u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, frames[0].type);
  EXPECT_EQ((std::vector<uint8_t>{ 0x0C, 0x0A, 0x0B, 0x01, 3, 1, 2, 3 }), frames[0].payload);
  EXPECT_EQ((std::vector<uint8_t>{ 0, 0, 0, DLE, 0 }), frames[1].payload);
  EXPECT_EQ((uint8_t) (frames[0].seq + 1), frames[1].seq);
  EXPECT_EQ(2u, ctx.cntCanRx);
}

TEST_F(Can4vscpAdapter, ForwardWithTimestamp)
{
  init(&allCallbacks, VSCP_CAN4VSCP_COMMAND_OPEN, 1);
  queueCan(0x1FFFFFFF, { 9 });
  EXPECT_EQ(1, vscp_can4vscp_adapter_forward_can(&ctx));

  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP, frames[0].type);
  EXPECT_EQ((std::vector<uint8_t>{ 0x1F, 0xFF, 0xFF, 0xFF, 0x01, 0x02, 0x03, 0x04, 1, 9 }), frames[0].payload);
}

TEST_F(Can4vscpAdapter, ForwardMultiFrames)
{
  request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 1, { 1, 10 });

  for (uint32_t i = 0; i < VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES + 2; i++) {
    queueCan(i, { (uint8_t) i });
  }

  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES, vscp_can4vscp_adapter_forward_can(&ctx));
  EXPECT_EQ(2, vscp_can4vscp_adapter_forward_can(&ctx));

  auto frames = output();
  ASSERT_EQ(2u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL, frames[0].type);
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_MAX_CANAL_FRAMES * 6u, frames[0].payload.size());
  EXPECT_EQ((std::vector<uint8_t>{ 0, 0, 0, 0, 1, 0 }),
            std::vector<uint8_t>(frames[0].payload.begin(), frames[0].payload.begin() + 6));
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL, frames[1].type);
  EXPECT_EQ((std::vector<uint8_t>{ 0, 0, 0, 5, 1, 5, 0, 0, 0, 6, 1, 6 }), frames[1].payload);
}

TEST_F(Can4vscpAdapter, ForwardMultiFramesWithTimestampHonoursHostLimit)
{
  init(&allCallbacks, VSCP_CAN4VSCP_COMMAND_OPEN, 1);
  request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CAPS_REQUEST, 1, { 1, 2 });
  queueCan(1, {});
  queueCan(2, {});
  queueCan(3, {});

  EXPECT_EQ(2, vscp_can4vscp_adapter_forward_can(&ctx));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_MULTI_FRAME_CANAL_TIMESTAMP, frames[0].type);
  EXPECT_EQ(18u, frames[0].payload.size());

  // A lone frame goes in a plain frame
  EXPECT_EQ(1, vscp_can4vscp_adapter_forward_can(&ctx));
  frames = output();
  ASSERT_EQ(1u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL_TIMESTAMP, frames[0].type);
}

TEST_F(Can4vscpAdapter, ForwardWriteFailureLosesFrames)
{
  queueCan(1, { 1 });
  mock.writeFailAfter = 5;
  EXPECT_EQ(0, vscp_can4vscp_adapter_forward_can(&ctx));
  EXPECT_EQ(0u, ctx.cntCanRx);
  EXPECT_EQ(1u, ctx.cntCanRxLost);
  EXPECT_TRUE(mock.canIn.empty()); // Taken from the queue, and lost

  // Once serial_write works again frames get through
  mock.serialOut.clear();
  mock.writeFailAfter = -1;
  queueCan(2, {});
  EXPECT_EQ(1, vscp_can4vscp_adapter_forward_can(&ctx));
  EXPECT_EQ(1u, ctx.cntCanRx);
  EXPECT_EQ(1u, ctx.cntCanRxLost);
}

TEST_F(Can4vscpAdapter, SendCanPushWriteFailure)
{
  const uint8_t data[] = { 1 };
  mock.writeFailAfter = 0;
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_can(&ctx, 1, 1, data));
  EXPECT_EQ(0u, ctx.cntCanRx);
  EXPECT_EQ(1u, ctx.cntCanRxLost);
}

TEST_F(Can4vscpAdapter, SendCanPush)
{
  const uint8_t data[] = { DLE, DLE };
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_OK, vscp_can4vscp_adapter_send_can(&ctx, 0x10101010, 2, data));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  EXPECT_EQ((std::vector<uint8_t>{ 0x10, 0x10, 0x10, 0x10, 2, DLE, DLE }), frames[0].payload);

  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_can(&ctx, 1, 9, data));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_can(&ctx, 1, 1, NULL));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_OK, vscp_can4vscp_adapter_send_can(&ctx, 1, 0, NULL));
}

TEST_F(Can4vscpAdapter, SendError)
{
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_OK, vscp_can4vscp_adapter_send_error(&ctx, 5, VSCP_SERIAL_DRIVER_ERROR_CHECKSUM));
  auto frames = output();
  ASSERT_EQ(1u, frames.size());
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_ERROR, frames[0].type);
  EXPECT_EQ(5, frames[0].seq);
  EXPECT_EQ(std::vector<uint8_t>{ VSCP_SERIAL_DRIVER_ERROR_CHECKSUM }, frames[0].payload);
}

TEST_F(Can4vscpAdapter, SetCanMode)
{
  vscp_can4vscp_adapter_set_can_mode(&ctx, VSCP_CAN4VSCP_COMMAND_OPEN);
  expectAck(request(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, 1, { 0, 0, 0, 1 }), 1);
  EXPECT_TRUE(mock.canModes.empty()); // Not a request to the CAN controller
}

//-----------------------------------------------------------------------------
// Main loop
//-----------------------------------------------------------------------------

TEST_F(Can4vscpAdapter, ProcessReadsSerialAndForwardsCan)
{
  auto a = hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 1, {});
  auto b = hostFrame(VSCP_SERIAL_DRIVER_FRAME_TYPE_NOOP, 2, {});
  mock.serialIn.insert(mock.serialIn.end(), a.begin(), a.end());
  mock.serialIn.insert(mock.serialIn.end(), b.begin(), b.end());
  queueCan(0x123, { 1 });

  // One host frame per call, plus the CAN frame
  EXPECT_EQ(2, vscp_can4vscp_adapter_process(&ctx));
  EXPECT_EQ(1, vscp_can4vscp_adapter_process(&ctx));
  EXPECT_EQ(0, vscp_can4vscp_adapter_process(&ctx));

  auto frames = output();
  ASSERT_EQ(3u, frames.size());
  expectAck(frames[0], 1);
  EXPECT_EQ(VSCP_SERIAL_DRIVER_FRAME_TYPE_CANAL, frames[1].type);
  expectAck(frames[2], 2);
}

TEST_F(Can4vscpAdapter, ProcessWithoutSerialRead)
{
  init(&minimalCallbacks, VSCP_CAN4VSCP_COMMAND_CLOSE);
  queueCan(0x123, { 1 });
  EXPECT_EQ(1, vscp_can4vscp_adapter_process(&ctx));
  EXPECT_EQ(1u, output().size());
}

TEST_F(Can4vscpAdapter, NullContextIsSafe)
{
  EXPECT_EQ(0, vscp_can4vscp_adapter_process(NULL));
  EXPECT_EQ(0, vscp_can4vscp_adapter_rx_byte(NULL, DLE));
  EXPECT_EQ(0, vscp_can4vscp_adapter_forward_can(NULL));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_can(NULL, 1, 0, NULL));
  EXPECT_EQ(VSCP_CAN4VSCP_ADAPTER_ERROR, vscp_can4vscp_adapter_send_error(NULL, 1, 1));
  vscp_can4vscp_adapter_set_can_mode(NULL, 0);
}
