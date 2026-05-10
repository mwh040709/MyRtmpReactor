#pragma once
#include "Buffer.h"
#include <vector>
#include <map>
#include <cstdint>

// A fully reassembled RTMP message
struct RtmpMessage {
    uint8_t  messageType = 0;
    uint32_t timestamp   = 0;
    uint32_t msgStreamId = 0;  // message stream ID (little-endian on wire)
    std::vector<uint8_t> payload;

    bool isEmpty() const { return payload.empty() && messageType == 0; }
};

// Per-chunk-stream state for reassembling split messages
struct ChunkStreamState {
    uint32_t lastAbsoluteTs     = 0;  // 上一个 chunk 的绝对时间戳
    uint32_t lastTimestampDelta = 0;  // 上一个 chunk 的时间戳增量
    uint32_t lastMsgLength      = 0;
    uint8_t  lastMsgType        = 0;
    uint32_t lastMsgStreamId    = 0;

    // ongoing partial message reassembly
    RtmpMessage partial;
    size_t     bytesReceived = 0;
};

class RtmpChunk {
public:
    // Attempt to read one complete message from buf.
    // Returns true if a complete message was reassembled (outMsg filled).
    // Returns false if more data is needed.
    // The consumed bytes are erased from buf.
    static bool readChunk(Buffer& buf,
                          std::map<uint32_t, ChunkStreamState>& states,
                          uint32_t inChunkSize,
                          RtmpMessage& outMsg);

    // Encode a full message into chunks, appending to out buffer.
    // csid must be <= 65599 (valid RTMP CSID range).
    static void writeMessage(std::vector<uint8_t>& out,
                             uint32_t csid,
                             const RtmpMessage& msg,
                             uint32_t outChunkSize);
private:
    static int readBasicHeader(const uint8_t* data, size_t len,
                               uint8_t& fmt, uint32_t& csid);
    static int readMessageHeader(const uint8_t* data, size_t len,
                                 uint8_t fmt,
                                 const ChunkStreamState& state,
                                 uint32_t& timestamp,
                                 uint32_t& msgLength,
                                 uint8_t&  msgType,
                                 uint32_t& msgStreamId);
};
