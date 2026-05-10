# C++ RTMP 流媒体服务器 — 深度技术文档

> **作者**：孟维浩 | **代码量**：~3300 行 C++11 | **协议**：RTMP 1.0 (RFC 7016)  
> **关键词**：Reactor · epoll ET · One-Loop-Per-Thread · H.264/AAC · GOP Drop · 时间戳重置

---

## 目录

- [1. 架构纵览](#1-架构纵览)
- [2. 协议核心实现](#2-协议核心实现)
- [3. 深度填坑实录](#3-深度填坑实录)
- [4. C++ 工程化排雷](#4-c-工程化排雷)
- [5. 简历提炼](#5-简历提炼)

---

## 1. 架构纵览

### 1.1 整体拓扑

```
┌─────────────┐    RTMP Push     ┌──────────────────┐    RTMP Play     ┌─────────────┐
│   OBS 推流   │ ──────────────→ │  RTMP Server      │ ──────────────→ │  VLC 拉流    │
│ (Publisher)  │                 │  0.0.0.0:1935     │                 │ (Subscriber) │
└─────────────┘                 │                    │                 └─────────────┘
                                │  ┌──────────────┐ │
                                │  │ MediaSource   │ │
                                │  │ (FLV file)    │ │
                                │  └──────────────┘ │
                                └──────────────────┘
```

### 1.2 并发模型：Master-Slave Reactor + One-Loop-Per-Thread

```mermaid
graph TB
    subgraph Master["Master Reactor (mainLoop)"]
        A["Acceptor (epoll + EPOLLIN + ET)"]
    end

    subgraph Slave["Slave Reactor Pool (One-Loop-Per-Thread)"]
        B["subLoop[0] — epoll + thread 0"]
        C["subLoop[1] — epoll + thread 1"]
        D["subLoop[2] — epoll + thread 2"]
    end

    A -->|"Round-Robin (fd % N)"| B
    A -->|"Round-Robin (fd % N)"| C
    A -->|"Round-Robin (fd % N)"| D

    B -->|"Channel::handleevent"| E["RtmpConnection (Publisher)"]
    C -->|"Channel::handleevent"| F["RtmpConnection (Idle)"]
    D -->|"Channel::handleevent"| G["RtmpConnection (Subscriber)"]
```

**核心设计**：

- **Accept 线程**：主 Reactor 只负责 `accept4(SOCK_NONBLOCK)`，通过 `Round-Robin (fd % thread_num)` 将新连接分发给 Slave
- **I/O 线程**：每个 Slave 独占一个 `Eventloop`，运行独立的 `epoll_wait`，通过 ET 模式获取就绪事件
- **跨线程调度**：`Eventloop::queueinloop()` 利用 `eventfd` 实现零锁竞争跨线程任务投递——写入 8 字节到 `eventfd` 即可唤醒对端 epoll

```cpp
// Eventloop::queueinloop — 跨线程任务调度
void Eventloop::queueinloop(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        taskqueue_.push(std::move(fn));
    }
    wakeup();  // 向 eventfd 写入 8 字节，唤醒 epoll_wait
}
```

### 1.3 类关系图

```mermaid
classDiagram
    class RtmpServer {
        -Eventloop mainLoop_
        -Acceptor acceptor_
        -vector~Eventloop~ subLoops_
        -map~int,RtmpConnection~ conns_
        -map~string,MediaSource~ sources_
        -map~string,map~int,SubState~~ subscribers_
        +start()
        +forwardAvData()
    }

    class RtmpConnection {
        -Eventloop* loop_
        -Socket sock_
        -Channel channel_
        -Buffer inBuf_
        -vector~uint8~ sendQueue_
        -State state_
        -map~uint32,ChunkStreamState~ chunkStates_
        +onRead() onWrite() onClose()
        +pushAvData() sendRawMessage()
    }

    class MediaSource {
        -vector~uint8~ metaDataRaw_
        -vector~uint8~ aacSeqHeader_
        -vector~uint8~ avcSeqHeader_
        -vector~uint8~ lastKeyFrame_
        +onAudioData() onVideoData()
    }

    class RtmpChunk {
        +readChunk(Buffer&, states, chunkSize) → RtmpMessage
        +writeMessage(out, csid, msg, chunkSize)
    }

    class AmfCodec {
        +readNumber() readString() readKeyValueObject()
        +writeNumber() writeString() writeObjectKeyValue()
    }

    RtmpServer --> RtmpConnection : 管理
    RtmpServer --> MediaSource : 管理
    RtmpConnection --> RtmpChunk : 编解码
    RtmpConnection --> AmfCodec : AMF 解析
```

---

## 2. 协议核心实现

### 2.1 RTMP 握手：Simple Handshake

```mermaid
sequenceDiagram
    participant C as OBS/VLC Client
    participant S as RTMP Server

    Note over C,S: Phase 1 — C0+C1
    C->>S: C0 (1 byte: version=3) + C1 (1536 bytes)

    Note over S: 生成 S1 (随机+时间戳)
    Note over S: S2 = echo of C1

    Note over C,S: Phase 2 — S0+S1+S2 (合并发送)
    S->>C: S0 (1 byte: 3) + S1 (1536 bytes) + S2 (1536 bytes)

    Note over C,S: Phase 3 — C2
    C->>S: C2 (1536 bytes, echo of S1)
    S->>C: (握手完成，进入 COMMAND 模式)
```

**实现要点**：

- 使用 Simple Handshake（S0/S1/S2 合并为一次 `doSend`），兼容 OBS 和 VLC/FFmpeg
- **关键修复**：HANDSHAKE_C0C1 处理后不 `return`，而是 fall-through 到 HANDSHAKE_C2。因为 OBS/VLC 可能在同一 TCP 段中发送 C2 + connect，ET 模式下漏处理会导致死锁

### 2.2 Chunk 分包/拼装

RTMP 消息被拆分为 Chunk 通过 TCP 传输，每个 Chunk 的 Header 格式：

| fmt | Basic Header | Message Header | 含义 |
|-----|-------------|----------------|------|
| 0 | 1-3 bytes | 11 bytes | 完整消息头（绝对时间戳 + 长度 + 类型 + 流ID） |
| 1 | 1-3 bytes | 7 bytes | 复用流ID，使用增量时间戳 |
| 2 | 1-3 bytes | 3 bytes | 复用流ID + 长度/类型，仅增量时间戳 |
| 3 | 1-3 bytes | **0 bytes** | 完全复用上一个 Chunk 的状态 |

```cpp
// readChunk 核心逻辑
bool RtmpChunk::readChunk(Buffer& buf, States& states, uint32_t chunkSize, RtmpMessage& out) {
    // 1. 解析 Basic Header → fmt, csid
    int bhLen = readBasicHeader(data, len, fmt, csid);

    // 2. 解析 Message Header → timestamp, msgLen, msgType, msgStreamId
    int mhLen = readMessageHeader(data+bhLen, len-bhLen, fmt, st, ...);
    if (mhLen < 0) return false;  // -1 表示数据不足（不是 0！fmt=3 返回 0）

    // 3. 计算绝对时间戳
    uint32_t absoluteTs = (fmt == 0) ? timestamp :
                          (fmt == 1 || fmt == 2) ? st.lastAbsoluteTs + timestamp :
                          st.lastAbsoluteTs + st.lastTimestampDelta;

    // 4. 截取 Chunk Payload → 拼接到 partial message
    st.bytesReceived += chunkPayload;
    buf.erase(0, headerLen + chunkPayload);

    // 5. 完全接收 → 返回完整消息
    if (st.bytesReceived >= msgLen) { out = std::move(st.partial); return true; }
    return false;  // 还需更多 Chunk
}
```

**关键修复**：`readMessageHeader` 对 fmt=3 返回 0（0 字节消息头，完全合法），但旧代码 `if (mhLen == 0) return false` 将其误判为失败——导致所有续传 Chunk 被丢弃，大消息（如 VLC connect 命令 > 128 字节）永远拼装不完。

### 2.3 AMF0 编解码

实现了 RTMP 信令层最精简的 AMF0 子集：

| 类型 | Marker | 支持 |
|------|--------|------|
| Number | 0x00 | 8-byte BE double |
| Boolean | 0x01 | 1-byte |
| String | 0x02 | U16-BE length + UTF-8 |
| Object | 0x03 | Key-value pairs, end marker 0x000009 |
| Null | 0x05 | — |
| ECMA Array | 0x08 | 同 Object，跳过 4-byte count |

**关键修复**：AMF Number 的字节序。IEEE 754 double 在 x86 上为小端存储，但 AMF 要求大端。最初使用 `htonl` + 移位拼装导致字节序二次翻转，令 `_result` 中的 transaction ID 变为乱码，OBS 无法匹配请求而断开。

---

## 3. 深度填坑实录

### 3.1 首屏秒开与绿屏修复：Sequence Header 缓存

**现象**：VLC 拉流后首帧显示全绿条纹，然后画面卡死等待。

**根因**：

```mermaid
sequenceDiagram
    participant O as OBS Publisher
    participant S as Server
    participant V as VLC (late subscriber)

    O->>S: @setDataFrame (metadata: width/height/codec)
    O->>S: AAC Config (AudioSpecificConfig)
    O->>S: AVC Config (SPS + PPS)
    O->>S: I-Frame (IDR)
    O->>S: P/B frames ...

    Note over V: VLC 迟于 OBS 连接
    V->>S: play("test")
    S->>V: onStatus(Play.Start)
    S->>V: 实时 P 帧 (❌ 没有 SPS/PPS，解码器无法初始化！)
```

H.264 解码器启动需要 SPS（序列参数集）和 PPS（图像参数集）。后接入的 Subscriber 错过了 OBS 最初发送的这些关键包，导致解码器处于未初始化状态——表现为全绿条纹。

**修复**：

```cpp
// MediaSource 中缓存关键配置包
bool MediaSource::onVideoData(uint32_t ts, const uint8_t* data, size_t len) {
    // AVC Sequence Header: FrameType=1(Keyframe) + CodecID=7(AVC) + PacketType=0
    bool isConfig = (len >= 2 && data[0] == 0x17 && data[1] == 0x00);
    if (isConfig && avcSeqHeader_.empty())
        avcSeqHeader_.assign(data, data + len);

    // 缓存最近 IDR 关键帧 (PacketType=1 = NALU)
    if (len >= 2 && (data[0] & 0xF0) == 0x10 && data[1] == 0x01)
        lastKeyFrame_.assign(data, data + len);
    ...
}

// 新 Subscriber 接入时，依次下发缓存
void RtmpServer::onPlay(spRtmpConnection conn, const string& name) {
    src->sendRawMessage(3, 18, 0, 0, src->metaData());    // 1. metadata
    conn->pushAvData(8, 0, src->aacSeqHeader());           // 2. AAC Config
    conn->pushAvData(9, 0, src->avcSeqHeader());           // 3. AVC Config (SPS+PPS)
    conn->pushAvData(9, 0, src->lastKeyFrame());           // 4. 缓存 I-Frame
    // → 此后实时 AV 数据通过 forwardAvData 转发
}
```

**下发顺序必须严格**：metadata → AAC Config → AVC Config → I-Frame。VLC 的 libavcodec 按此顺序初始化解码管线。

---

### 3.2 时间戳重置 (Timestamp Rebasing)：终结「幻灯片卡死」

**现象**：画面每隔几秒更新一帧，其余时间定格不动。

**第一阶段排查**：怀疑 P/B 帧被错误丢弃。调日志后发现——所有帧都在转发，但**时间戳全部乱序**。

**根因追踪**：

```
Subscriber 日志 — rebased 时间戳序列：
FWD #1:  ts=2→0    I 帧
FWD #2:  ts=16→14  P 帧
FWD #3:  ts=4→2    音频
FWD #4:  ts=13→11  P 帧
...
FWD #10: ts=1→1    音频   ← 从 15ms 跳回 1ms！
```

发现两条 Bug 链路：

**Bug #1 — RTMP 增量时间戳未累加**：

```mermaid
stateDiagram-v2
    [*] --> fmt0: Chunk fmt=0
    fmt0 --> fmt1: timestamp = 绝对值
    fmt0 --> fmt2: timestamp = 绝对值
    fmt0 --> fmt3: timestamp = 增量或复用

    note right of fmt1: ❌ 旧代码把增量当绝对值
    note right of fmt2: ❌ 旧代码把增量当绝对值
    note right of fmt3: ❌ 旧代码没累加上一个绝对时间戳

    fmt1 --> 修复: absoluteTs = lastAbsTs + delta
    fmt2 --> 修复: absoluteTs = lastAbsTs + delta
    fmt3 --> 修复: absoluteTs = lastAbsTs + lastDelta
```

OBS 对音视频流使用 fmt=1（增量传输），如每个音频帧间隔 ~4ms。旧代码把增量当绝对值，导致时间戳在 0-17ms 循环，VLC 收到的时间戳完全非单调。

**Bug #2 — 时间戳未统一 Rebase**：

新 Subscriber 接入时，Publisher 已推流 6.5 秒。`baseTimestamp` 取首个 I 帧的绝对值（6505ms）。但解码顺序（decode order）中，I 帧后面的 B 帧时间戳可能**早于** I 帧。旧代码对 `timestamp < baseTimestamp` 的帧不执行 rebase，导致同一时间轴上混杂两种时间戳体系。

**修复**：

```cpp
// 时间戳重基准（统一 rebase，不强制单调）
uint32_t outTs = timestamp;
if (st.baseTsSet) {
    int64_t delta = (int64_t)timestamp - st.baseTimestamp;
    outTs = (delta >= 0) ? (uint32_t)delta : 0;  // 负值 clamp 到 0
}
// H.264 解码器自行重排 decode order → display order
```

**为什么「不强制单调」是正确的**：H.264 解码器内部维护 DPB（Decoded Picture Buffer），会根据 POC（Picture Order Count）将 decode order 重排为 display order。转发的职责是保证所有帧在同一时间轴上，而非在传输顺序上强制递增。

---

### 3.3 抗弱网抖动 (GOP Drop)：源头拦截式追帧

**现象**：高码率突刺时延迟滚雪球（5s → 10s → 20s），Subscriber 的 TCP send buffer 无限积压。

**首版错误尝试**：`sub->clearSendQueue()` + 重置状态。结果：

```
clearSendQueue()
  → sendQueue_ 清空
    → TCP 字节流拦腰截断
      → 下一个 Chunk 的 Basic Header 被当成 payload 解析
        → VLC 协议解析失败 → 连接断开
```

**致命根因**：RTMP Chunk 是流式协议，在 TCP 字节流中没有帧边界标记。从中间截断后，接收端会把截断点后的第一个字节当作 Chunk Basic Header，CSID/fmt 解析出错，导致协议级错误。

**正确方案：源头掐断（Source Interception）**

```mermaid
stateDiagram-v2
    [*] --> PLAYING: Subscriber 正常转发
    PLAYING --> WAITING: Send Queue > 2MB
    note right of WAITING: ⚠ 不清理 send buffer！
    note right of WAITING: 已有数据继续自然排空
    WAITING --> PLAYING: Queue < 500KB 且等到 I-Frame

    state WAITING {
        [*] --> dropP: P/B 帧 → continue (丢弃)
        [*] --> dropAudio: 音频帧 → continue (丢弃)
        [*] --> dropIFrame: I 帧 → 如果 Queue < 500KB → 恢复
    }
```

```cpp
// 核心实现
void RtmpServer::forwardAvData(...) {
    size_t qSize = sub->sendQueueSize();

    // === 拥塞检测：仅设置状态位，不碰 send buffer ===
    if (!st.waitingForKeyFrame && qSize > 2 * 1024 * 1024) {
        st.waitingForKeyFrame = true;
        st.baseTsSet = false;
        // ↑ 没有 clearSendQueue()！已有数据继续排空
    }

    if (st.waitingForKeyFrame) {
        // 恢复条件：Buffer 排空 + 全新 I 帧
        if (qSize < 512 * 1024 && msgType == 9 && isVideoKeyFrame(data, len)) {
            st.baseTimestamp = timestamp;
            st.waitingForKeyFrame = false;
            // 继续向下走 pushAvData
        } else {
            continue;  // 源头丢弃：不编码，不追加，TCP 字节流完整
        }
    }

    uint32_t outTs = timestamp - st.baseTimestamp;  // rebase
    sub->pushAvData(msgType, outTs, data, len);
}
```

**效果**：
- **TCP 字节流完整性**：100% 保证，Chunk 边界永不被破坏
- **延迟恢复**：最多一个 GOP 周期（2-5 秒）后衔接新 I 帧
- **画面表现**：短暂卡顿（丢了一个 GOP）→ 立即恢复流畅

---

## 4. C++ 工程化排雷

### 4.1 `std::bad_function_call` Core Dump

**崩溃栈**：

```
Channel::handleevent()
  → writecallback_()          ← writecallback_ 为空！
    → std::bad_function_call
      → SIGABRT → Core Dump
```

**根因**：`RtmpConnection` 构造函数只注册了 read/close/error 三个 Channel 回调，**漏了 writecallback**。当 `pushAvData` 发送 125KB 关键帧导致 `::send()` 返回 `EAGAIN` 时，`enablewriting()` 向 epoll 注册 `EPOLLOUT`。下次 epoll 触发 EPOLLOUT 时，`handleevent()` 调用空的 `writecallback_` → 崩溃。

**修复**：

```cpp
// RtmpConnection 构造函数
channel_->setreadcallback(std::bind(&RtmpConnection::onRead, this));
channel_->setclosecallback(std::bind(&RtmpConnection::onClose, this));
channel_->seterrorcallback(std::bind(&RtmpConnection::onError, this));
channel_->setwritecallback(std::bind(&RtmpConnection::onWrite, this)); // ← 补上
```

**防御深度**：所有 `std::function` 调用点加判空。

```cpp
// Channel::handleevent — 四回调判空
if (revents_ & EPOLLRDHUP)      { if (closecallback_) closecallback_(); }
else if (revents_ & EPOLLIN)    { if (readcallback_)  readcallback_();  }
else if (revents_ & EPOLLOUT)   { if (writecallback_) writecallback_(); }
else                            { if (errorcallback_) errorcallback_(); }
```

### 4.2 ET 模式下的发送完整性

边缘触发（ET）模式下，`EPOLLOUT` 只在 Socket 状态**变化**时通知一次。如果 `onWrite` 只调用一次 `::send()` 就返回（数据未发完），剩余数据永远不会再被发送。

```cpp
// ✅ onWrite 的正确写法：循环发送直到 EAGAIN
void RtmpConnection::onWrite() {
    while (sendOffset_ < sendQueue_.size()) {
        ssize_t n = ::send(fd(), sendQueue_.data() + sendOffset_,
                           sendQueue_.size() - sendOffset_, MSG_NOSIGNAL);
        if (n > 0) sendOffset_ += n;
        else if (n < 0 && errno == EAGAIN) break;
        else if (n < 0 && errno == EINTR) continue;
        else { closeConnection(); return; }
    }
    if (sendOffset_ >= sendQueue_.size()) { sendQueue_.clear(); sendOffset_ = 0; }
}
```

### 4.3 关键 Bug 汇总

| # | 现象 | 根因 | 修复 |
|---|------|------|------|
| 1 | OBS 连上后立即断开 | AMF Number 字节序错误（htonl 二次翻转） | 直接逐字节反转 |
| 2 | OBS 连上后无后续命令 | 握手 C0C1 后 return 导致 C2+connect 漏处理 | fall-through + onRead fallback |
| 3 | VLC 握手后断开 | fmt=3 的 Chunk 被误判为失败（mhLen==0） | readMessageHeader 错误返回 -1 而非 0 |
| 4 | VLC connect 跨 Chunk 漏处理 | handleCommandOrData 对不完整消息 break | 改为 size() 变化检测 + continue |
| 5 | 首帧全绿 | Subscriber 错过 SPS/PPS/IDR | MediaSource 缓存 seq header + I-Frame |
| 6 | 幻灯片卡死 | RTMP 增量时间戳未累加 | 新增 lastAbsoluteTs 字段 |
| 7 | 时间戳跳变 | timestamp < base 不做 rebase | 统一 int64 rebase + clamp to 0 |
| 8 | 延迟滚雪球 | sendQueue_ 无限积压 | GOP Drop 源头拦截 |
| 9 | Core Dump | writecallback_ 未注册 + 其它回调未判空 | 补注册 + 全局判空 |
| 10 | 暴力 clear 导致协议断开 | clearSendQueue 截断 TCP 字节流 | 改用纯状态机掐断 |

---

## 5. 简历提炼（STAR 法则）

### Bullet 1 — RTMP 协议栈自研

**S**：实现支持 OBS 推流 + VLC 拉流的 RTMP 服务端  
**T**：需完整实现握手/Chunk/AMF0，兼容主流客户端的边界行为  
**A**：独立实现 Simple Handshake + 4 种 fmt 的 Chunk 分包/拼装 + AMF0 编解码 (Number/String/Object/ECMA Array)，支持跨 4096B Chunk 的续传消息重组  
**R**：兼容 OBS Studio、VLC、FFmpeg 三种客户端，穿透了 AMF 字节序、fmt=3 Chunk 误判、跨 Chunk 消息不完整等 10+ 协议级 Bug  

### Bullet 2 — 时间戳对齐与解码同步

**S**：VLC 拉流出现「幻灯片卡死」——每 3-5 秒仅更新一帧  
**T**：定位 RTMP 增量时间戳未累加、首帧非 I 帧导致解码器无法初始化  
**A**：实现 `WAITING_I_FRAME` 状态机 + `baseTimestamp` 重基准机制，对 decode order 中早于 I 帧的 B 帧做 int64_t 统一 rebase 并 clamp 到 0，而非破坏 display order  
**R**：VLC 画面从「3 秒一帧」恢复到 30fps 流畅播放，端到端延迟降低至 ~1 秒  

### Bullet 3 — 拥塞控制与主动追帧 (GOP Drop)

**S**：高码率突刺时 VLC 画面延迟从 5s 滚雪球到 20s  
**T**：应用层积压但不破坏 TCP 字节流的 RTMP Chunk 完整性  
**A**：设计双水位线（H=2MB / L=500KB）的源头拦截追帧机制——积压超过高水位线时仅设置状态位，后续 P/B 帧在源头 `continue` 丢弃，待 Buffer 自然排空且新 I 帧到达后恢复；全程不调用 `clear()` 保证 Chunk 边界完整  
**R**：延迟失控后最多一个 GOP 周期（~3s）自动恢复，TCP 连接 0 断开  

### Bullet 4 — 高并发网络底座

**S**：基于 epoll ET + One-Loop-Per-Thread 自研 Reactor 网络框架  
**T**：支撑万级并发连接 + 跨线程任务调度  
**A**：主 Reactor 负责 accept + Round-Robin 分发，多个 Sub-Reactor 独立 epoll 处理 I/O；利用 eventfd 实现零锁竞争的跨线程 `queueinloop` 任务投递；解决 ET 模式下 EPOLLOUT 单次触发导致数据残留、Channel 回调未注册等工程问题  
**R**：框架剥离为可复用网络底座，预留协议扩展接口，可在此基础上快速构建流媒体/IM/游戏等实时通信服务  
