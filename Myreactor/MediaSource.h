#pragma once
#include <string>
#include <vector>
#include <map>
#include <cstdint>
#include <memory>
#include <fstream>

class RtmpConnection;
using spRtmpConnection = std::shared_ptr<RtmpConnection>;

class MediaSource {
public:
    MediaSource(const std::string& streamName);
    ~MediaSource();

    const std::string& name() const { return streamName_; }

    // publisher management
    void setPublisher(spRtmpConnection conn);
    spRtmpConnection publisher() const { return publisher_.lock(); }
    bool hasPublisher() const { return !publisher_.expired(); }

    // metadata — 存储 @setDataFrame 的原始 AMF 字节
    void setMetaData(const std::vector<uint8_t>& rawAmf);
    const std::vector<uint8_t>& metaData() const { return metaDataRaw_; }

    // incoming AV data（返回 true 表示这是一个 config/sequence header）
    bool onAudioData(uint32_t timestamp, const uint8_t* data, size_t len);
    bool onVideoData(uint32_t timestamp, const uint8_t* data, size_t len);

    // 缓存的 sequence headers，用于新订阅者初始化
    const std::vector<uint8_t>& aacSeqHeader() const { return aacSeqHeader_; }
    const std::vector<uint8_t>& avcSeqHeader() const { return avcSeqHeader_; }
    bool hasAacConfig() const { return !aacSeqHeader_.empty(); }
    bool hasAvcConfig() const { return !avcSeqHeader_.empty(); }

    // 缓存最近的关键帧（IDR）和它的时间戳，供订阅者首帧加速
    const std::vector<uint8_t>& lastKeyFrame() const { return lastKeyFrame_; }
    uint32_t lastKeyFrameTs() const { return lastKeyFrameTs_; }
    bool hasKeyFrame() const { return !lastKeyFrame_.empty(); }

    // stats
    uint64_t audioFrames() const { return audioFrames_; }
    uint64_t videoFrames() const { return videoFrames_; }

private:
    std::string streamName_;
    std::weak_ptr<RtmpConnection> publisher_;

    std::vector<uint8_t>  metaDataRaw_;   // @setDataFrame AMF 原始数据
    std::vector<uint8_t>  aacSeqHeader_;  // AAC sequence header
    std::vector<uint8_t>  avcSeqHeader_;  // AVC sequence header (SPS+PPS)
    std::vector<uint8_t>  lastKeyFrame_;  // 最近的关键帧数据
    uint32_t              lastKeyFrameTs_ = 0;

    uint64_t audioFrames_ = 0;
    uint64_t videoFrames_ = 0;

    // write to FLV file for verification
    std::ofstream flvFile_;
    void writeFlvHeader();
};
