#include "RtmpChunk.h"
#include <cstring>
#include <cstdio>
#include <arpa/inet.h>

// ---------------------------------------------------------------------------
//  readBasicHeader  —  returns bytes consumed, fills fmt & csid
// ---------------------------------------------------------------------------
int RtmpChunk::readBasicHeader(const uint8_t* data, size_t len,
                               uint8_t& fmt, uint32_t& csid)
{
    if (len < 1) return 0;
    fmt  = (data[0] >> 6) & 0x03;
    csid = data[0] & 0x3f;

    if (csid == 0) {
        // 2-byte form
        if (len < 2) return 0;
        csid = uint32_t(data[1]) + 64;
        return 2;
    }
    if (csid == 1) {
        // 3-byte form
        if (len < 3) return 0;
        csid = uint32_t(data[1]) + uint32_t(data[2]) * 256 + 64;
        return 3;
    }
    // 1-byte form (csid 2–63)
    return 1;
}

// ---------------------------------------------------------------------------
//  readMessageHeader  —  returns bytes consumed (may be 0 for fmt==3!),
//                        or -1 on error (not enough data).
// ---------------------------------------------------------------------------
int RtmpChunk::readMessageHeader(const uint8_t* data, size_t len,
                                 uint8_t fmt,
                                 const ChunkStreamState& state,
                                 uint32_t& timestamp,
                                 uint32_t& msgLength,
                                 uint8_t&  msgType,
                                 uint32_t& msgStreamId)
{
    size_t pos = 0;

    // timestamp / timestamp delta  (3 bytes big-endian)
    if (fmt <= 2) {
        if (len < pos + 3) return -1;
        timestamp = (uint32_t(data[pos]) << 16) |
                    (uint32_t(data[pos+1]) << 8) |
                     uint32_t(data[pos+2]);
        pos += 3;
    } else {
        timestamp = state.lastTimestampDelta;
    }

    // message length + message type  (3 + 1 bytes)
    if (fmt <= 1) {
        if (len < pos + 4) return -1;
        msgLength = (uint32_t(data[pos]) << 16) |
                    (uint32_t(data[pos+1]) << 8) |
                     uint32_t(data[pos+2]);
        pos += 3;
        msgType = data[pos++];
    } else {
        msgLength = state.lastMsgLength;
        msgType   = state.lastMsgType;
    }

    // message stream id  (4 bytes little-endian)
    if (fmt == 0) {
        if (len < pos + 4) return -1;
        uint32_t le;
        memcpy(&le, data + pos, 4);
        msgStreamId = le;
        pos += 4;
    } else {
        msgStreamId = state.lastMsgStreamId;
    }

    // extended timestamp (4 bytes)
    if (timestamp == 0xFFFFFF) {
        if (len < pos + 4) return -1;
        timestamp = (uint32_t(data[pos]) << 24) |
                    (uint32_t(data[pos+1]) << 16) |
                    (uint32_t(data[pos+2]) << 8) |
                     uint32_t(data[pos+3]);
        pos += 4;
    }

    return (int)pos;  // may be 0 for fmt==3 (no bytes consumed)
}

// ---------------------------------------------------------------------------
//  readChunk  —  pull one chunk from buf; return true when a complete
//                message is reassembled into outMsg.
// ---------------------------------------------------------------------------
bool RtmpChunk::readChunk(Buffer& buf,
                          std::map<uint32_t, ChunkStreamState>& states,
                          uint32_t inChunkSize,
                          RtmpMessage& outMsg)
{
    if (buf.size() < 1) return false;

    const uint8_t* data = (const uint8_t*)buf.data();
    size_t bufLen = buf.size();

    uint8_t  fmt;
    uint32_t csid;
    int bhLen = readBasicHeader(data, bufLen, fmt, csid);
    if (bhLen == 0) return false;

    // get or create per-stream state
    ChunkStreamState& st = states[csid];

    uint32_t timestamp = 0, msgLen = 0, msgStreamId = 0;
    uint8_t  msgType = 0;
    int mhLen = readMessageHeader(data + bhLen, bufLen - bhLen,
                                  fmt, st, timestamp, msgLen, msgType, msgStreamId);
    if (mhLen < 0) return false;  // error: not enough data for required header

    // --- 计算绝对时间戳 ---
    // fmt=0: timestamp 是绝对值
    // fmt=1,2: timestamp 是增量 → 累加上一个绝对时间戳
    // fmt=3: timestamp = lastDelta → 累加上一个绝对时间戳
    uint32_t absoluteTs = timestamp;
    if (fmt == 1 || fmt == 2) {
        absoluteTs = st.lastAbsoluteTs + timestamp;
    } else if (fmt == 3) {
        absoluteTs = st.lastAbsoluteTs + st.lastTimestampDelta;
    }

    // 更新状态
    st.lastAbsoluteTs     = absoluteTs;
    st.lastTimestampDelta  = timestamp;
    st.lastMsgLength       = msgLen;
    st.lastMsgType         = msgType;
    st.lastMsgStreamId     = msgStreamId;

    size_t headerLen = bhLen + mhLen;

    // how many payload bytes in this chunk?
    size_t remaining = msgLen - st.bytesReceived;
    size_t chunkPayload = (remaining < inChunkSize) ? remaining : inChunkSize;

    if (bufLen < headerLen + chunkPayload) return false;  // need more data

    // append payload to partial message
    if (st.bytesReceived == 0) {
        st.partial = RtmpMessage();
        st.partial.messageType  = msgType;
        st.partial.timestamp    = absoluteTs;  // 使用累加后的绝对时间戳
        st.partial.msgStreamId  = msgStreamId;
        st.partial.payload.reserve(msgLen);
    }
    st.partial.payload.insert(st.partial.payload.end(),
                              data + headerLen,
                              data + headerLen + chunkPayload);
    st.bytesReceived += chunkPayload;

    buf.erase(0, headerLen + chunkPayload);

    // complete?
    if (st.bytesReceived >= msgLen) {
        outMsg = std::move(st.partial);
        st.partial = RtmpMessage();
        st.bytesReceived = 0;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
//  writeChunkHeader  —  helper to write basic header + optional msg header + ext ts
// ---------------------------------------------------------------------------
static void writeChunkHeader(std::vector<uint8_t>& out,
                             uint32_t csid, uint8_t fmt,
                             uint32_t timestamp,
                             uint32_t msgLength,
                             uint8_t  msgType,
                             uint32_t msgStreamId,
                             bool includeMsgHeader)
{
    // -- basic header --
    if (csid < 64) {
        out.push_back((fmt << 6) | (csid & 0x3f));
    } else if (csid < 320) {
        out.push_back((fmt << 6) | 0);
        out.push_back(uint8_t(csid - 64));
    } else {
        out.push_back((fmt << 6) | 1);
        uint32_t v = csid - 64;
        out.push_back(uint8_t(v & 0xff));
        out.push_back(uint8_t((v >> 8) & 0xff));
    }

    bool extTs = (timestamp >= 0xFFFFFF);
    uint32_t tsField = extTs ? 0xFFFFFF : timestamp;

    if (includeMsgHeader) {
        // timestamp (3 bytes BE)
        out.push_back(uint8_t(tsField >> 16));
        out.push_back(uint8_t((tsField >> 8) & 0xff));
        out.push_back(uint8_t(tsField & 0xff));

        // message length (3 bytes BE)
        out.push_back(uint8_t(msgLength >> 16));
        out.push_back(uint8_t((msgLength >> 8) & 0xff));
        out.push_back(uint8_t(msgLength & 0xff));

        // message type (1 byte)
        out.push_back(msgType);

        // message stream id (4 bytes LE)
        out.insert(out.end(), (uint8_t*)&msgStreamId, (uint8_t*)&msgStreamId + 4);
    }

    // extended timestamp
    if (extTs) {
        out.push_back(uint8_t(timestamp >> 24));
        out.push_back(uint8_t((timestamp >> 16) & 0xff));
        out.push_back(uint8_t((timestamp >> 8) & 0xff));
        out.push_back(uint8_t(timestamp & 0xff));
    }
}

// ---------------------------------------------------------------------------
//  writeMessage  —  encode a full message into chunks, append to out.
// ---------------------------------------------------------------------------
void RtmpChunk::writeMessage(std::vector<uint8_t>& out,
                             uint32_t csid,
                             const RtmpMessage& msg,
                             uint32_t outChunkSize)
{
    uint32_t plen   = (uint32_t)msg.payload.size();
    uint32_t ts     = msg.timestamp;
    bool     first  = true;
    size_t   offset = 0;

    while (offset < plen) {
        size_t chunkLen = plen - offset;
        if (chunkLen > outChunkSize) chunkLen = outChunkSize;

        writeChunkHeader(out, csid,
                         first ? 0 : 3,   // fmt=0 first chunk, fmt=3 continuation
                         ts, plen, msg.messageType, msg.msgStreamId,
                         first);          // includeMsgHeader only for first chunk

        out.insert(out.end(),
                   msg.payload.begin() + offset,
                   msg.payload.begin() + offset + chunkLen);
        offset += chunkLen;
        first   = false;
    }
}
