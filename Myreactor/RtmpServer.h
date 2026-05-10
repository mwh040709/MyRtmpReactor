#pragma once
#include "Eventloop.h"
#include "Acceptor.h"
#include "RtmpConnection.h"
#include "MediaSource.h"
#include "ThreadPool.h"
#include <map>
#include <set>
#include <string>
#include <memory>
#include <atomic>

// 每个订阅者的私有状态
struct SubscriberState {
    bool     waitingForKeyFrame = true;   // 是否在等 I 帧
    int64_t  baseTimestamp      = 0;      // 时间戳基准（I 帧的 publisher ts）
    bool     baseTsSet          = false;  // baseTimestamp 是否已设置
};

class RtmpServer {
public:
    RtmpServer(const std::string& ip, uint16_t port,
               int subThreadNum = 3);
    ~RtmpServer();

    void start();

    spMediaSource getOrCreateSource(const std::string& streamName);

private:
    void onAccept(std::unique_ptr<Socket> clientSock);
    void onRtmpClose(spRtmpConnection conn);
    void onPublish(spRtmpConnection conn, const std::string& streamName);
    void onPlay(spRtmpConnection conn, const std::string& streamName);
    void onMetaData(spRtmpConnection conn, const uint8_t* data, size_t len);
    void onAvData(spRtmpConnection conn, uint8_t msgType, uint32_t timestamp,
                  const uint8_t* data, size_t len);

    // 向所有订阅者转发 AV 数据
    void forwardAvData(const std::string& streamName,
                       spRtmpConnection publisher,
                       uint8_t msgType, uint32_t timestamp,
                       const uint8_t* data, size_t len);

    std::string ip_;
    uint16_t    port_;
    int         subThreadNum_;

    std::unique_ptr<Eventloop> mainLoop_;
    std::unique_ptr<Acceptor>  acceptor_;
    std::vector<std::unique_ptr<Eventloop>> subLoops_;
    ThreadPool                 threadPool_;

    // fd → RtmpConnection
    std::map<int, spRtmpConnection> conns_;
    std::mutex connsMutex_;

    // streamName → MediaSource
    std::map<std::string, spMediaSource> sources_;
    std::mutex sourcesMutex_;

    // streamName → 订阅者 fd → 状态
    std::map<std::string, std::map<int, SubscriberState>> subscribers_;
    std::mutex subMutex_;

    std::atomic<bool> running_{false};
};
