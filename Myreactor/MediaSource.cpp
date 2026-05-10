#include "MediaSource.h"
#include <cstdio>
#include <cstring>

// FLV tag types
static const uint8_t FLV_TAG_AUDIO = 8;
static const uint8_t FLV_TAG_VIDEO = 9;
static const uint8_t FLV_TAG_SCRIPT = 18;

MediaSource::MediaSource(const std::string& streamName)
    : streamName_(streamName)
{
    // write FLV to file in current directory
    std::string filename = streamName_ + ".flv";
    flvFile_.open(filename, std::ios::binary);
    if (flvFile_.is_open()) {
        writeFlvHeader();
        printf("[MediaSource] %s -> recording to %s\n",
               streamName_.c_str(), filename.c_str());
    }
}

MediaSource::~MediaSource()
{
    if (flvFile_.is_open()) {
        flvFile_.close();
    }
}

void MediaSource::setPublisher(spRtmpConnection conn)
{
    publisher_ = conn;
}

void MediaSource::setMetaData(const std::vector<uint8_t>& rawAmf)
{
    metaDataRaw_ = rawAmf;
    printf("[MediaSource] %s: cached %zu bytes of metadata\n",
           streamName_.c_str(), rawAmf.size());
}

void MediaSource::writeFlvHeader()
{
    // FLV header: "FLV" + version(1) + flags(5=audio+video) + headerSize(4=9)
    uint8_t header[] = {
        'F', 'L', 'V',           // signature
        0x01,                     // version
        0x05,                     // flags: audio | video
        0x00, 0x00, 0x00, 0x09,  // header size = 9
        0x00, 0x00, 0x00, 0x00   // PreviousTagSize0 = 0
    };
    flvFile_.write((const char*)header, sizeof(header));
}

static void writeFlvTag(std::ofstream& file, uint8_t tagType,
                        uint32_t timestamp,
                        const uint8_t* data, size_t len)
{
    // PreviousTagSize (4 bytes BE) — written before each tag except the first
    // Actually FLV format: PreviousTagSize comes AFTER each tag, and before the first
    // tag there's already a 0x00000000 from the header.
    // We'll write PreviousTagSize AFTER writing the tag, at the beginning of the next call.

    // Tag header: type(1) + dataSize(3 BE) + timestamp(3 BE) + timestampExtended(1) + streamID(3, always 0)
    uint32_t dataSize = (uint32_t)len;
    uint8_t  tsExt    = uint8_t(timestamp >> 24);

    uint8_t tagHdr[11];
    tagHdr[0]  = tagType;
    tagHdr[1]  = uint8_t(dataSize >> 16);
    tagHdr[2]  = uint8_t((dataSize >> 8) & 0xff);
    tagHdr[3]  = uint8_t(dataSize & 0xff);
    tagHdr[4]  = uint8_t((timestamp >> 16) & 0xff);
    tagHdr[5]  = uint8_t((timestamp >> 8) & 0xff);
    tagHdr[6]  = uint8_t(timestamp & 0xff);
    tagHdr[7]  = tsExt;
    tagHdr[8]  = 0;                    // StreamID
    tagHdr[9]  = 0;
    tagHdr[10] = 0;

    file.write((const char*)tagHdr, sizeof(tagHdr));
    file.write((const char*)data, len);

    // PreviousTagSize = 11 + dataSize
    uint32_t prevTagSize = 11 + dataSize;
    uint8_t pts[4];
    pts[0] = uint8_t(prevTagSize >> 24);
    pts[1] = uint8_t((prevTagSize >> 16) & 0xff);
    pts[2] = uint8_t((prevTagSize >> 8) & 0xff);
    pts[3] = uint8_t(prevTagSize & 0xff);
    file.write((const char*)pts, 4);

    file.flush();
}

bool MediaSource::onAudioData(uint32_t timestamp, const uint8_t* data, size_t len)
{
    audioFrames_++;
    // 检测 AAC sequence header: SoundFormat==10(AAC) && AACPacketType==0
    // AAC: data[0] high nibble == 0xA0, data[1] == 0x00 (sequence header)
    bool isConfig = (len >= 2 && (data[0] & 0xF0) == 0xA0 && data[1] == 0x00);
    if (isConfig && aacSeqHeader_.empty()) {
        aacSeqHeader_.assign(data, data + len);
        printf("[MediaSource] %s: cached AAC seq header (%zu bytes)\n",
               streamName_.c_str(), len);
    }
    if (flvFile_.is_open()) {
        writeFlvTag(flvFile_, FLV_TAG_AUDIO, timestamp, data, len);
    }
    return isConfig;
}

bool MediaSource::onVideoData(uint32_t timestamp, const uint8_t* data, size_t len)
{
    videoFrames_++;
    // AVC sequence header: FrameType=1(Keyframe) && CodecID=7(AVC) → 0x17
    // && AVC PacketType=0 → data[1]==0x00
    bool isConfig = (len >= 2 && data[0] == 0x17 && data[1] == 0x00);
    if (isConfig && avcSeqHeader_.empty()) {
        avcSeqHeader_.assign(data, data + len);
        printf("[MediaSource] %s: cached AVC seq header (%zu bytes)\n",
               streamName_.c_str(), len);
    }

    // 缓存最近的关键帧+I-frame: FrameType=1(Keyframe) && AVC PacketType==1(NALU)
    if (len >= 2 && (data[0] & 0xF0) == 0x10 && data[1] == 0x01) {
        lastKeyFrame_.assign(data, data + len);
        lastKeyFrameTs_ = timestamp;
    }

    if (flvFile_.is_open()) {
        writeFlvTag(flvFile_, FLV_TAG_VIDEO, timestamp, data, len);
    }
    return isConfig;
}
