#include "RtmpServer.h"
#include <cstdio>
#include <sys/syscall.h>

RtmpServer::RtmpServer(const std::string& ip, uint16_t port, int subThreadNum)
    : ip_(ip)
    , port_(port)
    , subThreadNum_(subThreadNum)
    , mainLoop_(new Eventloop)
    , acceptor_(new Acceptor(mainLoop_.get(), ip, port))
    , threadPool_(subThreadNum, "RTMP-IO")
{
    // 创建子 Reactor 线程
    for (int i = 0; i < subThreadNum; i++) {
        subLoops_.emplace_back(new Eventloop);
        subLoops_[i]->setepolltimeoutcallback([](Eventloop* loop) {
            // 空闲回调，当前不做操作
        });
        threadPool_.addtask([this, i]() {
            printf("[RTMP] sub-loop %d thread %ld started\n",
                   i, syscall(SYS_gettid));
            subLoops_[i]->run();
        });
    }

    // Acceptor 回调：新连接到达
    acceptor_->setnewconnectioncb(
        std::bind(&RtmpServer::onAccept, this, std::placeholders::_1));

    printf("[RTMP] server listening on %s:%d with %d IO threads\n",
           ip.c_str(), port, subThreadNum);
}

RtmpServer::~RtmpServer()
{
    running_ = false;
}

void RtmpServer::start()
{
    running_ = true;
    mainLoop_->run();  // 阻塞在当前线程
}

void RtmpServer::onAccept(std::unique_ptr<Socket> clientSock)
{
    int fd = clientSock->fd();
    // Round-Robin 分配到子 Reactor
    int idx = fd % subThreadNum_;

    auto conn = std::make_shared<RtmpConnection>(
        subLoops_[idx].get(), std::move(clientSock));

    conn->setCloseCallback(
        std::bind(&RtmpServer::onRtmpClose, this, std::placeholders::_1));
    conn->setPublishCallback(
        std::bind(&RtmpServer::onPublish, this,
                  std::placeholders::_1, std::placeholders::_2));
    conn->setPlayCallback(
        std::bind(&RtmpServer::onPlay, this,
                  std::placeholders::_1, std::placeholders::_2));
    conn->setAvDataCallback(
        std::bind(&RtmpServer::onAvData, this,
                  std::placeholders::_1, std::placeholders::_2,
                  std::placeholders::_3, std::placeholders::_4,
                  std::placeholders::_5));
    conn->setMetaDataCallback(
        std::bind(&RtmpServer::onMetaData, this,
                  std::placeholders::_1, std::placeholders::_2,
                  std::placeholders::_3));

    {
        std::lock_guard<std::mutex> lock(connsMutex_);
        conns_[fd] = conn;
    }

    printf("[RTMP] accepted fd=%d assigned to sub-loop %d (total conns=%zu)\n",
           fd, idx, conns_.size());
}

void RtmpServer::onRtmpClose(spRtmpConnection conn)
{
    int fd = conn->fd();
    printf("[RTMP] connection fd=%d closed (pub=%d sub=%d)\n",
           fd, conn->isPublisher(), conn->isSubscriber());

    if (conn->isSubscriber()) {
        std::lock_guard<std::mutex> lock(subMutex_);
        auto it = subscribers_.find(conn->playName());
        if (it != subscribers_.end()) {
            it->second.erase(fd);
            if (it->second.empty()) subscribers_.erase(it);
        }
    }

    {
        std::lock_guard<std::mutex> lock(connsMutex_);
        conns_.erase(fd);
    }
}

void RtmpServer::onPublish(spRtmpConnection conn, const std::string& streamName)
{
    auto src = getOrCreateSource(streamName);
    src->setPublisher(conn);

    printf("[RTMP] stream '%s' is now published (fd=%d)\n",
           streamName.c_str(), conn->fd());
}

void RtmpServer::onPlay(spRtmpConnection conn, const std::string& streamName)
{
    int fd = conn->fd();
    {
        std::lock_guard<std::mutex> lock(subMutex_);
        // 初始化订阅者状态：等待 I 帧，时间戳基准未设置
        subscribers_[streamName][fd] = SubscriberState{};
    }
    printf("[RTMP] subscriber fd=%d added for stream '%s' (total subs=%zu)\n",
           fd, streamName.c_str(),
           subscribers_[streamName].size());

    // 向新订阅者发送缓存的解码初始化数据
    spMediaSource src;
    {
        std::lock_guard<std::mutex> lock(sourcesMutex_);
        auto it = sources_.find(streamName);
        if (it != sources_.end()) src = it->second;
    }

    if (src) {
        // 1) 发送 @setDataFrame metadata（type=18, csid=3, msgStreamId=0）
        const auto& meta = src->metaData();
        if (!meta.empty()) {
            printf("[RTMP] fd=%d sending cached metadata (%zu bytes)\n",
                   fd, meta.size());
            conn->sendRawMessage(3, 18, 0, 0, meta.data(), meta.size());
        }

        // 2) 发送 AAC sequence header（type=8, csid=4）
        if (src->hasAacConfig()) {
            const auto& aac = src->aacSeqHeader();
            printf("[RTMP] fd=%d sending cached AAC config (%zu bytes)\n",
                   fd, aac.size());
            conn->pushAvData(8, 0, aac.data(), aac.size());
        }

        // 3) 发送 AVC sequence header（type=9, csid=6）
        if (src->hasAvcConfig()) {
            const auto& avc = src->avcSeqHeader();
            printf("[RTMP] fd=%d sending cached AVC config (%zu bytes)\n",
                   fd, avc.size());
            conn->pushAvData(9, 0, avc.data(), avc.size());
        }

        // 4) 发送最近的关键帧——时间戳设为 0，避免与后续 rebased 流产生跳变
        if (src->hasKeyFrame()) {
            const auto& kf = src->lastKeyFrame();
            printf("[RTMP] fd=%d sending cached keyframe (%zu bytes) at ts=0\n",
                   fd, kf.size());
            conn->pushAvData(9, 0, kf.data(), kf.size());
        }
    }

    printf("[RTMP] subscriber fd=%d ready, waiting for AV data\n", fd);
}

void RtmpServer::onMetaData(spRtmpConnection conn,
                            const uint8_t* data, size_t len)
{
    std::string streamName = conn->publishName();
    if (streamName.empty()) return;

    auto src = getOrCreateSource(streamName);
    src->setMetaData(std::vector<uint8_t>(data, data + len));
    printf("[RTMP] metadata cached for stream '%s'\n", streamName.c_str());
}

void RtmpServer::onAvData(spRtmpConnection conn, uint8_t msgType,
                          uint32_t timestamp,
                          const uint8_t* data, size_t len)
{
    std::string streamName = conn->publishName();
    if (streamName.empty()) return;

    // 写入 FLV 文件
    spMediaSource src;
    {
        std::lock_guard<std::mutex> lock(sourcesMutex_);
        auto it = sources_.find(streamName);
        if (it != sources_.end()) src = it->second;
    }
    if (src) {
        if (msgType == 8)
            src->onAudioData(timestamp, data, len);
        else if (msgType == 9)
            src->onVideoData(timestamp, data, len);
    }

    // 转发给所有订阅者
    forwardAvData(streamName, conn, msgType, timestamp, data, len);
}

// 判断是否为视频 I 帧（关键帧 + NALU，非 sequence header）
static bool isVideoKeyFrame(const uint8_t* data, size_t len)
{
    return len >= 2
        && (data[0] & 0xF0) == 0x10     // FrameType == 1 (keyframe)
        && data[1] == 0x01;              // AVC PacketType == 1 (NALU, 非 seq hdr)
}

void RtmpServer::forwardAvData(const std::string& streamName,
                               spRtmpConnection publisher,
                               uint8_t msgType, uint32_t timestamp,
                               const uint8_t* data, size_t len)
{
    std::lock_guard<std::mutex> lock(subMutex_);
    auto it = subscribers_.find(streamName);
    if (it == subscribers_.end()) return;

    // 拥塞阈值
    static const size_t HIGH_WATERMARK = 2 * 1024 * 1024;   // 2MB：触发丢帧
    static const size_t LOW_WATERMARK  = 512 * 1024;        // 500KB：允许恢复

    std::vector<int> deadFds;
    for (auto& kv : it->second) {
        int fd = kv.first;
        SubscriberState& st = kv.second;

        spRtmpConnection sub;
        {
            std::lock_guard<std::mutex> lock2(connsMutex_);
            auto cit = conns_.find(fd);
            if (cit != conns_.end()) sub = cit->second;
        }
        if (!sub || !sub->isSubscriber()) {
            deadFds.push_back(fd);
            continue;
        }

        size_t qSize = sub->sendQueueSize();

        // === 拥塞检测：队列超 2MB → 掐断源头，不碰 send buffer ===
        if (!st.waitingForKeyFrame && qSize > HIGH_WATERMARK) {
            st.waitingForKeyFrame = true;
            st.baseTsSet          = false;
            printf("[RTMP] fd=%d GOP_DROP: queue=%zuKB > 2MB, "
                   "stopping source (send buffer drains naturally)\n",
                   fd, qSize / 1024);
        }

        // --- I 帧等待 / 拥塞丢帧状态 ---
        if (st.waitingForKeyFrame) {
            // 恢复条件：队列降到 LOW_WATERMARK 以下 且 等到新的 I 帧
            if (qSize < LOW_WATERMARK && msgType == 9 && isVideoKeyFrame(data, len)) {
                st.baseTimestamp      = timestamp;
                st.baseTsSet          = true;
                st.waitingForKeyFrame = false;
                printf("[RTMP] fd=%d GOP_RESUME: queue=%zuKB < 500KB, "
                       "I-frame at pub_ts=%u\n", fd, qSize / 1024, timestamp);
                // 继续往下走到 pushAvData（发送这个 I 帧）
            } else {
                // 还在等待：既不追加新数据到 send buffer，也不清空已有数据
                continue;
            }
        }

        // --- 时间戳重基准 ---
        uint32_t outTs = timestamp;
        if (st.baseTsSet) {
            int64_t delta = (int64_t)timestamp - st.baseTimestamp;
            outTs = (delta >= 0) ? (uint32_t)delta : 0;
        }

        sub->pushAvData(msgType, outTs, data, len);
    }

    // 清理死连接
    for (int fd : deadFds) {
        it->second.erase(fd);
    }
    if (it->second.empty()) {
        subscribers_.erase(streamName);
    }
}

spMediaSource RtmpServer::getOrCreateSource(const std::string& streamName)
{
    std::lock_guard<std::mutex> lock(sourcesMutex_);
    auto it = sources_.find(streamName);
    if (it != sources_.end()) return it->second;

    auto src = std::make_shared<MediaSource>(streamName);
    sources_[streamName] = src;
    return src;
}
