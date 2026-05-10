#include "RtmpConnection.h"
#include "AmfCodec.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>

// ============================================
// ================================
//  构造 / 析构
// ============================================================================

RtmpConnection::RtmpConnection(Eventloop* loop, std::unique_ptr<Socket> sock)
    : loop_(loop)
    , sock_(std::move(sock))
    , channel_(new Channel(loop_, sock_->fd()))
{
    channel_->setreadcallback(std::bind(&RtmpConnection::onRead, this));
    channel_->setclosecallback(std::bind(&RtmpConnection::onClose, this));
    channel_->seterrorcallback(std::bind(&RtmpConnection::onError, this));
    channel_->setwritecallback(std::bind(&RtmpConnection::onWrite, this));
    channel_->useet();
    channel_->enablereading();

    printf("[RTMP] new connection fd=%d from %s:%d\n",
           sock_->fd(), sock_->ip().c_str(), sock_->port());
}

RtmpConnection::~RtmpConnection()
{
    printf("[RTMP] connection fd=%d destroyed\n", sock_->fd());
}

// ============================================================================
//  网络事件
// ============================================================================

void RtmpConnection::onRead()
{
    // 循环读取直到 EAGAIN（ET 模式标准做法）
    char buf[4096];
    while (true) {
        ssize_t n = ::read(fd(), buf, sizeof(buf));
        if (n > 0) {
            inBuf_.append(buf, n);
        } else if (n == 0) {
            closeConnection();
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            closeConnection();
            return;
        }
    }

    // 根据状态机处理已接收的数据
    // 注意：handleHandshake 可能会在内部把状态从 HANDSHAKE 变为 COMMAND
    // 并处理部分命令数据。此处加 fallback 确保不会漏掉数据。
    if (inBuf_.size() > 0) {
        printf("[RTMP] fd=%d onRead: state=%d processing %zu bytes\n",
               fd(), state_, inBuf_.size());
    }
    switch (state_) {
    case HANDSHAKE_C0C1:
    case HANDSHAKE_C2:
        handleHandshake();
        // 握手可能在内部把状态变为 COMMAND，检查是否有剩余数据
        if (state_ == COMMAND || state_ == STREAMING) {
            if (inBuf_.size() > 0) handleCommandOrData();
        }
        break;
    case COMMAND:
    case STREAMING:
        handleCommandOrData();
        break;
    }
}

void RtmpConnection::onWrite()
{
    // ET 模式下必须循环发送直到 EAGAIN，否则残留数据可能永远不会发送
    while (sendOffset_ < sendQueue_.size()) {
        ssize_t n = ::send(fd(),
                           sendQueue_.data() + sendOffset_,
                           sendQueue_.size() - sendOffset_,
                           MSG_NOSIGNAL);
        if (n > 0) {
            sendOffset_ += n;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;  // 内核缓冲区满，等待下次 EPOLLOUT
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            printf("[RTMP] fd=%d onWrite error: %s\n", fd(), strerror(errno));
            closeConnection();
            return;
        }
    }

    if (sendOffset_ >= sendQueue_.size()) {
        channel_->disablewriting();
        sendQueue_.clear();
        sendOffset_ = 0;
    }
}

void RtmpConnection::onClose()
{
    printf("[RTMP] fd=%d onClose (EPOLLRDHUP)\n", fd());
    closeConnection();
}

void RtmpConnection::onError()
{
    printf("[RTMP] fd=%d onError\n", fd());
    closeConnection();
}

void RtmpConnection::closeConnection()
{
    printf("[RTMP] fd=%d closeConnection called, state=%d\n", fd(), state_);
    if (closeCb_) closeCb_(shared_from_this());
}

// ============================================================================
//  握手
// ============================================================================

void RtmpConnection::handleHandshake()
{
    if (state_ == HANDSHAKE_C0C1) {
        // C0 (1 byte) + C1 (1536 bytes) = 1537 bytes
        if (inBuf_.size() < 1537) return;

        const uint8_t* data = (const uint8_t*)inBuf_.data();
        uint8_t version = data[0];
        printf("[RTMP] fd=%d C0 version=%d\n", fd(), version);

        // 保存 C1 数据（用于 S2 回显）
        c1Data_.assign(data + 1, data + 1537);
        inBuf_.erase(0, 1537);

        // 生成 S1 随机数据
        s1Data_.resize(1536);
        int urand = ::open("/dev/urandom", O_RDONLY);
        if (urand >= 0) {
            ::read(urand, s1Data_.data(), 1536);
            ::close(urand);
        } else {
            for (size_t i = 0; i < 1536; i++)
                s1Data_[i] = uint8_t(rand() & 0xff);
        }
        uint32_t now = uint32_t(time(nullptr));
        s1Data_[0] = uint8_t(now >> 24);
        s1Data_[1] = uint8_t((now >> 16) & 0xff);
        s1Data_[2] = uint8_t((now >> 8) & 0xff);
        s1Data_[3] = uint8_t(now & 0xff);
        memset(s1Data_.data() + 4, 0, 4);

        sendHandshakeS0S1S2();
        state_ = HANDSHAKE_C2;
        printf("[RTMP] fd=%d sent S0+S1+S2, waiting for C2\n", fd());
        // 不 return — OBS 可能在同一次 TCP 发送中带了 C2+connect，
        // 如果 return 了，这些数据只有在下次 epoll 触发时才会被处理。
        // 但 epoll 是 ET 模式，除非有新数据到达，否则不会再触发。
        // 所以必须在这里继续 fall through 检查 C2。
    }

    if (state_ == HANDSHAKE_C2) {
        // C2 (1536 bytes)
        if (inBuf_.size() < 1536) return;

        inBuf_.erase(0, 1536);
        state_ = COMMAND;
        printf("[RTMP] fd=%d handshake complete, entering command mode\n", fd());

        // 处理 C2 之后紧随的命令数据（如 connect）
        // VLC/ffmpeg 经常在 C2 后紧跟着 connect 命令（合并在同一个 TCP 段）
        if (inBuf_.size() > 0) {
            printf("[RTMP] fd=%d processing %zu buffered bytes after handshake\n",
                   fd(), inBuf_.size());
            // 打印前 32 字节供调试
            const uint8_t* p = (const uint8_t*)inBuf_.data();
            printf("[RTMP] fd=%d buf hex: ", fd());
            for (size_t i = 0; i < inBuf_.size() && i < 32; i++)
                printf("%02x ", p[i]);
            printf("\n");
            handleCommandOrData();
        } else {
            printf("[RTMP] fd=%d no buffered data after handshake, waiting for client\n",
                   fd());
        }
    }
}

void RtmpConnection::sendHandshakeS0S1S2()
{
    std::vector<uint8_t> out;
    out.reserve(1 + 1536 + 1536);

    // S0: version 3
    out.push_back(0x03);

    // S1: 1536 bytes (random + timestamp)
    out.insert(out.end(), s1Data_.begin(), s1Data_.end());

    // S2: echo C1 (same as C1 data)
    out.insert(out.end(), c1Data_.begin(), c1Data_.end());

    doSend(out);
}

// ============================================================================
//  命令 / 数据处理（COMMAND 和 STREAMING 状态共用）
// ============================================================================

// 辅助：为消息 payload 创建 AmfReader（自动处理 AMF3 0x00 标记）
static AmfReader makeReader(const RtmpMessage& msg)
{
    const uint8_t* p = msg.payload.data();
    size_t len = msg.payload.size();
    size_t off = 0;
    if ((msg.messageType == 17 || msg.messageType == 15) && len > 0 && p[0] == 0x00)
        off = 1;
    return AmfReader(p + off, len - off);
}

void RtmpConnection::handleCommandOrData()
{
    static thread_local int s_callCount = 0;
    s_callCount++;
    printf("[RTMP] fd=%d handleCommandOrData #%d: buf=%zu bytes inChunkSize=%u\n",
           fd(), s_callCount, inBuf_.size(), inChunkSize_);

    while (inBuf_.size() > 0) {
        size_t before = inBuf_.size();
        RtmpMessage msg;
        bool complete = RtmpChunk::readChunk(inBuf_, chunkStates_,
                                             inChunkSize_, msg);
        if (complete) {
            handleMessage(msg);
            if (state_ == HANDSHAKE_C0C1) break;
        } else if (inBuf_.size() == before) {
            // readChunk 完全没有消费数据 → 数据不足
            const uint8_t* p = (const uint8_t*)inBuf_.data();
            printf("[RTMP] fd=%d handleCommandOrData: need more data "
                   "(buf=%zu) hex:", fd(), inBuf_.size());
            for (size_t i = 0; i < inBuf_.size() && i < 20; i++)
                printf(" %02x", p[i]);
            printf("\n");
            break;
        } else {
            // 消费了部分 chunk 但消息不完整，继续处理后续 chunk
            printf("[RTMP] fd=%d handleCommandOrData: continuing, "
                   "buf reduced %zu→%zu\n", fd(), before, inBuf_.size());
        }
    }
}

void RtmpConnection::handleMessage(const RtmpMessage& msg)
{
    switch (msg.messageType) {
    case 1:  // Set Chunk Size
        handleSetChunkSize(msg);
        break;
    case 3:  // Acknowledgement — 客户端告知已接收的字节数，忽略
        break;
    case 4:  // User Control Message (Ping/Pong/StreamBegin 等)
        {
            if (msg.payload.size() >= 2) {
                uint16_t eventType = (uint16_t(msg.payload[0]) << 8) |
                                      uint16_t(msg.payload[1]);
                if (eventType == 6 && msg.payload.size() >= 6) {
                    // Ping Request: 回复 Ping Response
                    uint8_t pong[6];
                    pong[0] = 0x00; pong[1] = 0x07;  // eventType=7 (Ping Response)
                    memcpy(pong + 2, msg.payload.data() + 2, 4);  // 原样返回 timestamp
                    sendControlMessage(2, 4, pong, 6);
                    printf("[RTMP] fd=%d ping/pong\n", fd());
                }
                // 其它事件（StreamBegin=0, StreamEOF=1 等）忽略
            }
        }
        break;
    case 20: // AMF0 Command
    case 17: // AMF3 Command
        try {
            AmfReader rdr = makeReader(msg);
            if (rdr.eof()) break;
            std::string cmdName = rdr.readString();
            double      txId    = rdr.readNumber();

            printf("[RTMP] fd=%d command: %s (txId=%.0f)\n",
                   fd(), cmdName.c_str(), txId);

            if (cmdName == "connect")        handleConnect(msg);
            else if (cmdName == "createStream") handleCreateStream(msg);
            else if (cmdName == "publish")      handlePublish(msg);
            else if (cmdName == "play")         handlePlay(msg);
            else if (cmdName == "releaseStream") handleReleaseStream(msg);
            else if (cmdName == "FCPublish")     handleFCPublish(msg);
            else if (cmdName == "deleteStream") { /* ignore */ }
            else if (cmdName == "getStreamLength") {
                // VLC 在 play 前发送，直播流返回时长 0
                sendCommandResult(3, txId, [](AmfWriter& w) {
                    w.writeNull();
                    w.writeNumber(0.0);
                });
                printf("[RTMP] fd=%d getStreamLength -> 0 (live)\n", fd());
            }
            else if (cmdName == "checkBandwidth") {
                sendCommandResult(3, txId, [](AmfWriter& w) {
                    w.writeNull();
                    w.writeNull();
                });
                printf("[RTMP] fd=%d checkBandwidth ok\n", fd());
            }
            else {
                printf("[RTMP] fd=%d unknown command: %s\n", fd(), cmdName.c_str());
            }
        } catch (const std::exception& e) {
            printf("[RTMP] fd=%d command parse error: %s\n", fd(), e.what());
        }
        break;
    case 8:  // Audio
    case 9:  // Video
        {
            static thread_local uint64_t s_frameCount = 0;
            s_frameCount++;
            if (s_frameCount % 100 == 1) {
                printf("[RTMP] fd=%d AV frame #%llu type=%d ts=%u size=%zu\n",
                       fd(), (unsigned long long)s_frameCount,
                       msg.messageType, msg.timestamp, msg.payload.size());
            }
            if (avDataCb_) {
                avDataCb_(shared_from_this(), msg.messageType,
                          msg.timestamp, msg.payload.data(), msg.payload.size());
            }
        }
        break;
    case 18: // AMF0 Data (metadata like @setDataFrame)
    case 15: // AMF3 Data
        {
            try {
                AmfReader rdr = makeReader(msg);
                if (rdr.eof()) break;
                std::string cmd = rdr.readString();
                printf("[RTMP] fd=%d data command: %s\n", fd(), cmd.c_str());
                if (cmd == "@setDataFrame") {
                    // 缓存原始 AMF payload，供新订阅者初始化
                    if (metaDataCb_) {
                        metaDataCb_(shared_from_this(),
                                    msg.payload.data(), msg.payload.size());
                    }
                    if (rdr.peekType() == AmfType::STRING) {
                        std::string handler = rdr.readString();
                        printf("[RTMP] fd=%d @setDataFrame handler: %s\n",
                               fd(), handler.c_str());
                    }
                    if (!rdr.eof() && (rdr.peekType() == AmfType::OBJECT ||
                                       rdr.peekType() == AmfType::ECMA_ARRAY)) {
                        auto meta = rdr.readKeyValueObject();
                        printf("[RTMP] fd=%d metadata: width=%s height=%s\n",
                               fd(), meta["width"].c_str(), meta["height"].c_str());
                    }
                }
            } catch (const std::exception& e) {
                printf("[RTMP] fd=%d AMF data parse error: %s\n",
                       fd(), e.what());
            }
        }
        break;
    default:
        printf("[RTMP] fd=%d unhandled message type=%d len=%zu\n",
               fd(), msg.messageType, msg.payload.size());
        break;
    }
}

// ============================================================================
//  具体命令处理
// ============================================================================

void RtmpConnection::handleConnect(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    std::string cmdName = rdr.readString();  // "connect"
    double      txId    = rdr.readNumber();

    auto props = rdr.readKeyValueObject();
    if (props.count("app")) appName_ = props["app"];

    // 1) Window Acknowledgement Size (type=5, csid=2)
    {
        uint32_t ackSize = htonl(5000000);
        sendControlMessage(2, 5, (const uint8_t*)&ackSize, 4);
    }

    // 2) Set Peer Bandwidth (type=6, csid=2): 5 bytes (size + limit type)
    {
        uint8_t bw[5];
        uint32_t sz = htonl(5000000);
        memcpy(bw, &sz, 4);
        bw[4] = 2;  // dynamic
        sendControlMessage(2, 6, bw, 5);
    }

    // 3) Set Chunk Size (type=1, csid=2)
    {
        uint32_t cs = htonl(4096);
        outChunkSize_ = 4096;
        sendControlMessage(2, 1, (const uint8_t*)&cs, 4);
    }

    // 4) _result (csid=3)
    sendCommandResult(3, txId, [this](AmfWriter& w) {
        // properties object
        w.beginObject();
        w.writeObjectKeyValue("fmsVer", "FMS/3,0,1,123");
        w.writeObjectKeyValue("capabilities", 31.0);
        w.writeObjectKeyValue("mode", 1.0);
        w.endObject();
        // information object
        w.beginObject();
        w.writeObjectKeyValue("level", "status");
        w.writeObjectKeyValue("code", "NetConnection.Connect.Success");
        w.writeObjectKeyValue("description", "Connection succeeded.");
        w.writeObjectKeyValue("objectEncoding", 0.0);
        w.endObject();
    });

    printf("[RTMP] fd=%d connect ok, app=%s\n", fd(), appName_.c_str());
}

void RtmpConnection::handleCreateStream(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    rdr.readString();   // "createStream"
    double txId = rdr.readNumber();

    // 分配 stream ID
    streamId_ = 1;

    sendCommandResult(3, txId, [this](AmfWriter& w) {
        w.writeNull();            // properties
        w.writeNumber(streamId_); // information: stream ID
    });

    printf("[RTMP] fd=%d createStream -> streamId=%u\n", fd(), streamId_);
}

void RtmpConnection::handlePublish(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    rdr.readString();   // "publish"
    double txId = rdr.readNumber();
    rdr.readNull();     // command object = null

    if (rdr.peekType() == AmfType::STRING)
        publishName_ = rdr.readString();

    std::string pubType = "live";
    if (rdr.peekType() == AmfType::STRING)
        pubType = rdr.readString();

    state_ = STREAMING;
    printf("[RTMP] fd=%d publish: name=%s type=%s msgStreamId=%u\n",
           fd(), publishName_.c_str(), pubType.c_str(), msg.msgStreamId);

    // onStatus: 必须使用与 publish 命令相同的 msgStreamId
    uint32_t respStreamId = msg.msgStreamId ? msg.msgStreamId : streamId_;
    sendOnStatus(3, respStreamId, txId,
                 "status", "NetStream.Publish.Start",
                 publishName_ + " is now published.");

    if (publishCb_) publishCb_(shared_from_this(), publishName_);
}

void RtmpConnection::handlePlay(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    rdr.readString();   // "play"
    double txId = rdr.readNumber();
    rdr.readNull();     // command object = null

    if (rdr.peekType() == AmfType::STRING)
        playName_ = rdr.readString();

    // 可选参数：start, duration, reset — 全部忽略，直接从当前 GOP 开始
    state_ = STREAMING;
    printf("[RTMP] fd=%d play: name=%s msgStreamId=%u\n",
           fd(), playName_.c_str(), msg.msgStreamId);

    // 1) Stream Begin (user control, csid=2)
    sendUserControl(0, streamId_);  // eventType=0 = StreamBegin

    // 2) onStatus Play.Start — msgStreamId 必须与 play 命令一致
    uint32_t respStreamId = msg.msgStreamId ? msg.msgStreamId : streamId_;
    sendOnStatus(3, respStreamId, txId,
                 "status", "NetStream.Play.Start",
                 "Started playing " + playName_ + ".");

    // 通知 RtmpServer：此连接是 subscriber
    if (playCb_) playCb_(shared_from_this(), playName_);
}

void RtmpConnection::handleReleaseStream(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    rdr.readString();   // "releaseStream"
    double txId = rdr.readNumber();
    rdr.readNull();     // command object = null
    // 忽略后续的 streamName 参数

    sendCommandResult(3, txId, [](AmfWriter& w) {
        w.writeNull();
    });
    printf("[RTMP] fd=%d releaseStream\n", fd());
}

void RtmpConnection::handleFCPublish(const RtmpMessage& msg)
{
    AmfReader rdr = makeReader(msg);
    rdr.readString();   // "FCPublish"
    double txId = rdr.readNumber();
    rdr.readNull();     // command object = null
    // 忽略后续的 streamName 参数

    sendCommandResult(3, txId, [](AmfWriter& w) {
        w.writeNull();
    });
    printf("[RTMP] fd=%d FCPublish\n", fd());
}

void RtmpConnection::handleSetChunkSize(const RtmpMessage& msg)
{
    if (msg.payload.size() >= 4) {
        uint32_t val;
        memcpy(&val, msg.payload.data(), 4);
        inChunkSize_ = ntohl(val);
        printf("[RTMP] fd=%d set inChunkSize=%u\n", fd(), inChunkSize_);
    }
}

// ============================================================================
//  发送辅助函数
// ============================================================================

void RtmpConnection::sendControlMessage(uint32_t csid, uint8_t msgType,
                                        const uint8_t* data, size_t len)
{
    RtmpMessage msg;
    msg.messageType  = msgType;
    msg.msgStreamId  = 0;  // control messages use stream 0
    msg.timestamp    = 0;
    msg.payload.assign(data, data + len);

    std::vector<uint8_t> chunk;
    RtmpChunk::writeMessage(chunk, csid, msg, outChunkSize_);
    doSend(chunk);
}

void RtmpConnection::sendCommandResult(
    uint32_t csid, double txId,
    const std::function<void(AmfWriter&)>& bodyFn)
{
    AmfWriter aw;
    aw.writeString("_result");
    aw.writeNumber(txId);
    bodyFn(aw);

    RtmpMessage msg;
    msg.messageType  = 20;  // AMF0 command
    msg.msgStreamId  = 0;
    msg.timestamp    = 0;
    msg.payload      = aw.data();

    // DEBUG: dump first 64 bytes of AMF payload
    printf("[RTMP] fd=%d _result AMF(%zuB): ", fd(), msg.payload.size());
    for (size_t i = 0; i < msg.payload.size() && i < 48; i++)
        printf("%02x ", msg.payload[i]);
    printf("\n");

    std::vector<uint8_t> chunk;
    RtmpChunk::writeMessage(chunk, csid, msg, outChunkSize_);
    printf("[RTMP] fd=%d _result chunk total=%zu bytes (csid=%u outChunkSize=%u)\n",
           fd(), chunk.size(), csid, outChunkSize_);
    doSend(chunk);
}

void RtmpConnection::sendOnStatus(uint32_t csid, uint32_t msgStreamId,
                                  double txId,
                                  const std::string& level,
                                  const std::string& code,
                                  const std::string& description)
{
    AmfWriter aw;
    aw.writeString("onStatus");
    aw.writeNumber(txId);
    aw.writeNull();  // command object = null

    aw.beginObject();
    aw.writeObjectKeyValue("level", level);
    aw.writeObjectKeyValue("code", code);
    aw.writeObjectKeyValue("description", description);
    aw.endObject();

    RtmpMessage msg;
    msg.messageType  = 20;
    msg.msgStreamId  = msgStreamId;
    msg.timestamp    = 0;
    msg.payload      = aw.data();

    printf("[RTMP] fd=%d onStatus(streamId=%u): code=%s payload=%zuB\n",
           fd(), msgStreamId, code.c_str(), msg.payload.size());

    std::vector<uint8_t> chunk;
    RtmpChunk::writeMessage(chunk, csid, msg, outChunkSize_);
    doSend(chunk);
}

void RtmpConnection::sendUserControl(uint16_t eventType, uint32_t streamId)
{
    // User Control Message (type=4, csid=2)
    // Format: eventType(2 bytes BE) + eventData(可变)
    // StreamBegin: eventType=0, eventData=streamId(4 bytes BE)
    uint8_t buf[6];
    buf[0] = uint8_t(eventType >> 8);
    buf[1] = uint8_t(eventType & 0xff);
    uint32_t sid = htonl(streamId);
    memcpy(buf + 2, &sid, 4);
    sendControlMessage(2, 4, buf, 6);
    printf("[RTMP] fd=%d sendUserControl StreamBegin streamId=%u\n",
           fd(), streamId);
}

void RtmpConnection::sendRawMessage(uint32_t csid, uint8_t msgType,
                                    uint32_t msgStreamId, uint32_t timestamp,
                                    const uint8_t* data, size_t len)
{
    RtmpMessage msg;
    msg.messageType  = msgType;
    msg.msgStreamId  = msgStreamId;
    msg.timestamp    = timestamp;
    msg.payload.assign(data, data + len);

    std::vector<uint8_t> chunk;
    RtmpChunk::writeMessage(chunk, csid, msg, outChunkSize_);
    doSend(chunk);
}

void RtmpConnection::clearSendQueue()
{
    sendQueue_.clear();
    sendOffset_ = 0;
    channel_->disablewriting();
}

void RtmpConnection::pushAvData(uint8_t msgType, uint32_t timestamp,
                                const uint8_t* data, size_t len)
{
    uint32_t csid = (msgType == 8) ? 4 : 6;

    RtmpMessage amsg;
    amsg.messageType  = msgType;
    amsg.msgStreamId  = streamId_;
    amsg.timestamp    = timestamp;
    amsg.payload.assign(data, data + len);

    auto spChunk = std::make_shared<std::vector<uint8_t>>();
    RtmpChunk::writeMessage(*spChunk, csid, amsg, outChunkSize_);

    auto self = shared_from_this();
    auto doPushSend = [self, spChunk]() {
        size_t offset = 0;
        while (offset < spChunk->size()) {
            ssize_t n = ::send(self->fd(), spChunk->data() + offset,
                               spChunk->size() - offset, MSG_NOSIGNAL);
            if (n > 0) {
                offset += n;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                self->sendQueue_.insert(self->sendQueue_.end(),
                                        spChunk->begin() + offset,
                                        spChunk->end());
                self->sendOffset_ = 0;
                self->channel_->enablewriting();
                return;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                printf("[RTMP] fd=%d pushAvData send error: %s\n",
                       self->fd(), strerror(errno));
                return;
            }
        }
    };

    if (loop_->isinloopthread()) {
        doPushSend();
    } else {
        loop_->queueinloop(std::move(doPushSend));
    }
}

void RtmpConnection::doSend(const std::vector<uint8_t>& data)
{
    bool wasIdle = (sendOffset_ >= sendQueue_.size());

    printf("[RTMP] fd=%d doSend: appending %zu bytes, wasIdle=%d, queue_was=%zu\n",
           fd(), data.size(), wasIdle, sendQueue_.size());

    sendQueue_.insert(sendQueue_.end(), data.begin(), data.end());

    if (wasIdle) {
        sendOffset_ = 0;
        // ET 模式：循环发送直到 EAGAIN 或全部发完
        while (sendOffset_ < sendQueue_.size()) {
            ssize_t n = ::send(fd(),
                               sendQueue_.data() + sendOffset_,
                               sendQueue_.size() - sendOffset_,
                               MSG_NOSIGNAL);
            if (n > 0) {
                sendOffset_ += n;
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                break;
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                printf("[RTMP] fd=%d send error: %s (errno=%d)\n",
                       fd(), strerror(errno), errno);
                closeConnection();
                return;
            }
        }
        printf("[RTMP] fd=%d doSend: sent %zu/%zu bytes\n",
               fd(), sendOffset_, sendQueue_.size());
    }

    if (sendOffset_ < sendQueue_.size()) {
        channel_->enablewriting();
        printf("[RTMP] fd=%d doSend: pending %zu bytes, write event enabled\n",
               fd(), sendQueue_.size() - sendOffset_);
    } else {
        sendQueue_.clear();
        sendOffset_ = 0;
    }
}
