#pragma once
#include "Socket.h"
#include "Channel.h"
#include "Eventloop.h"
#include "Buffer.h"
#include "RtmpChunk.h"
#include <memory>
#include <functional>
#include <vector>
#include <map>

class MediaSource;
using spMediaSource = std::shared_ptr<MediaSource>;

class RtmpConnection : public std::enable_shared_from_this<RtmpConnection> {
public:
    enum State {
        HANDSHAKE_C0C1 = 0,
        HANDSHAKE_C2   = 1,
        COMMAND        = 2,
        STREAMING      = 3
    };

    RtmpConnection(Eventloop* loop, std::unique_ptr<Socket> sock);
    ~RtmpConnection();

    int  fd() const { return sock_->fd(); }
    State state() const { return state_; }

    // --- 回调设置 ---
    using CloseCallback = std::function<void(std::shared_ptr<RtmpConnection>)>;
    void setCloseCallback(CloseCallback cb) { closeCb_ = std::move(cb); }

    // 推流发布
    using PublishCallback = std::function<void(std::shared_ptr<RtmpConnection>,
                                               const std::string& streamName)>;
    void setPublishCallback(PublishCallback cb) { publishCb_ = std::move(cb); }

    // 拉流播放
    using PlayCallback = std::function<void(std::shared_ptr<RtmpConnection>,
                                            const std::string& streamName)>;
    void setPlayCallback(PlayCallback cb) { playCb_ = std::move(cb); }

    // 音视频数据到达（推流端）
    using AvDataCallback = std::function<void(std::shared_ptr<RtmpConnection>,
                                              uint8_t msgType,
                                              uint32_t timestamp,
                                              const uint8_t* data, size_t len)>;
    void setAvDataCallback(AvDataCallback cb) { avDataCb_ = std::move(cb); }

    // metadata (@setDataFrame) 到达
    using MetaDataCallback = std::function<void(std::shared_ptr<RtmpConnection>,
                                                const uint8_t* data, size_t len)>;
    void setMetaDataCallback(MetaDataCallback cb) { metaDataCb_ = std::move(cb); }

    // 身份：publisher / subscriber
    bool isPublisher() const { return !publishName_.empty(); }
    bool isSubscriber() const { return !playName_.empty(); }
    const std::string& publishName() const { return publishName_; }
    const std::string& playName() const { return playName_; }

    // 向此连接推送 AV 数据（用于 subscriber 转发）
    void pushAvData(uint8_t msgType, uint32_t timestamp,
                    const uint8_t* data, size_t len);

    // 发送任意 RTMP 消息（用于 metadata 等非 AV 数据）
    void sendRawMessage(uint32_t csid, uint8_t msgType,
                        uint32_t msgStreamId, uint32_t timestamp,
                        const uint8_t* data, size_t len);

    // 发送队列水位查询和清空（供拥塞控制使用）
    size_t sendQueueSize() const { return sendQueue_.size() - sendOffset_; }
    void   clearSendQueue();

    // --- 网络事件 ---
    void onRead();
    void onWrite();
    void onClose();
    void onError();

private:
    // 握手
    void handleHandshake();
    void sendHandshakeS0S1S2();
    void sendC2Echo();

    // 命令循环（COMMAND → STREAMING）
    void handleCommandOrData();

    // 处理单条完整 RTMP 消息
    void handleMessage(const RtmpMessage& msg);

    // 具体命令处理
    void handleConnect(const RtmpMessage& msg);
    void handleCreateStream(const RtmpMessage& msg);
    void handlePublish(const RtmpMessage& msg);
    void handlePlay(const RtmpMessage& msg);
    void handleReleaseStream(const RtmpMessage& msg);
    void handleFCPublish(const RtmpMessage& msg);
    void handleSetChunkSize(const RtmpMessage& msg);

    // 辅助
    void sendControlMessage(uint32_t csid, uint8_t msgType,
                            const uint8_t* data, size_t len);
    void sendCommandResult(uint32_t csid, double txId,
                           const std::function<void(class AmfWriter&)>& bodyFn);
    void sendOnStatus(uint32_t csid, uint32_t msgStreamId, double txId,
                      const std::string& level, const std::string& code,
                      const std::string& description);
    void sendUserControl(uint16_t eventType, uint32_t streamId);

    void doSend(const std::vector<uint8_t>& data);
    void closeConnection();

    // 成员
    State                        state_ = HANDSHAKE_C0C1;
    Eventloop*                   loop_  = nullptr;
    std::unique_ptr<Socket>      sock_;
    std::unique_ptr<Channel>     channel_;
    Buffer                       inBuf_;

    // 待发送数据队列
    std::vector<uint8_t>         sendQueue_;
    size_t                       sendOffset_ = 0;

    // 握手数据
    std::vector<uint8_t>         c1Data_;
    std::vector<uint8_t>         s1Data_;

    // chunk 重组状态
    std::map<uint32_t, ChunkStreamState> chunkStates_;
    uint32_t                     inChunkSize_  = 128;
    uint32_t                     outChunkSize_ = 128;

    // 流信息
    std::string                  appName_;
    std::string                  publishName_;
    std::string                  playName_;
    uint32_t                     streamId_ = 0;

    // 回调
    CloseCallback    closeCb_;
    PublishCallback  publishCb_;
    PlayCallback     playCb_;
    AvDataCallback   avDataCb_;
    MetaDataCallback metaDataCb_;
};

using spRtmpConnection = std::shared_ptr<RtmpConnection>;
