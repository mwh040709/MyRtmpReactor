#include "AmfCodec.h"
#include <stdexcept>
#include <cstring>
#include <arpa/inet.h>

// ---------- big-endian helpers ----------
static uint16_t readU16be(const uint8_t* p) {
    return (uint16_t(p[0]) << 8) | uint16_t(p[1]);
}
static uint32_t readU32be(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8)  |  uint32_t(p[3]);
}
static void writeU16be(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(uint8_t(v >> 8));
    buf.push_back(uint8_t(v & 0xff));
}
static void writeU32be(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(uint8_t(v >> 24));
    buf.push_back(uint8_t((v >> 16) & 0xff));
    buf.push_back(uint8_t((v >> 8) & 0xff));
    buf.push_back(uint8_t(v & 0xff));
}
static void writeU64be(std::vector<uint8_t>& buf, uint64_t v) {
    writeU32be(buf, uint32_t(v >> 32));
    writeU32be(buf, uint32_t(v & 0xffffffff));
}

// ========== AmfReader ==========

uint8_t AmfReader::peekType() const {
    if (pos_ >= len_) return 0xff;
    return data_[pos_];
}

void AmfReader::readNull() {
    uint8_t marker = readByte();
    if (marker != AmfType::NULL_VAL)
        throw std::runtime_error("AMF: expected Null marker, got " +
                                 std::to_string(marker));
}

uint8_t AmfReader::readByte() {
    if (pos_ >= len_) throw std::runtime_error("AMF: read past end");
    return data_[pos_++];
}

double AmfReader::readNumber() {
    uint8_t marker = readByte();
    if (marker != AmfType::NUMBER)
        throw std::runtime_error("AMF: expected Number marker");
    if (pos_ + 8 > len_) throw std::runtime_error("AMF: Number truncated");
    // AMF number is 8-byte big-endian double.  Reverse bytes for LE host.
    double val;
    uint8_t* dst = (uint8_t*)&val;
    for (int i = 0; i < 8; i++)
        dst[7 - i] = data_[pos_ + i];
    pos_ += 8;
    return val;
}

bool AmfReader::readBool() {
    uint8_t marker = readByte();
    if (marker != AmfType::BOOLEAN)
        throw std::runtime_error("AMF: expected Boolean marker");
    return readByte() != 0;
}

std::string AmfReader::readString() {
    uint8_t marker = readByte();
    if (marker != AmfType::STRING)
        throw std::runtime_error("AMF: expected String marker");
    if (pos_ + 2 > len_)
        throw std::runtime_error("AMF: String length truncated");
    uint16_t slen = readU16be(data_ + pos_);
    pos_ += 2;
    if (pos_ + slen > len_)
        throw std::runtime_error("AMF: String data truncated");
    std::string s(reinterpret_cast<const char*>(data_ + pos_), slen);
    pos_ += slen;
    return s;
}

std::map<std::string, std::string> AmfReader::readKeyValueObject() {
    std::map<std::string, std::string> result;
    uint8_t marker = readByte();
    if (marker == AmfType::NULL_VAL) return result;
    if (marker == AmfType::OBJECT) {
        goto parse_pairs;
    }
    if (marker == AmfType::ECMA_ARRAY) {
        // skip 4-byte count
        pos_ += 4;
        goto parse_pairs;
    }
    throw std::runtime_error("AMF: expected Object/ECMA Array, got " +
                             std::to_string(marker));

parse_pairs:
    while (pos_ + 3 <= len_) {
        uint16_t keyLen = readU16be(data_ + pos_);
        pos_ += 2;
        if (keyLen == 0) {
            // end marker: 0x00 0x00 0x09
            if (pos_ < len_ && data_[pos_] == AmfType::OBJECT) {
                pos_++; // skip end marker type
            }
            break;
        }
        if (pos_ + keyLen > len_) break;
        std::string key(reinterpret_cast<const char*>(data_ + pos_), keyLen);
        pos_ += keyLen;
        // value: read as string or number (simplified for RTMP commands)
        uint8_t vm = readByte();
        if (vm == AmfType::STRING) {
            if (pos_ + 2 > len_) break;
            uint16_t vlen = readU16be(data_ + pos_);
            pos_ += 2;
            if (pos_ + vlen > len_) break;
            result[key] = std::string(reinterpret_cast<const char*>(data_ + pos_), vlen);
            pos_ += vlen;
        } else if (vm == AmfType::NUMBER) {
            double v = 0;
            if (pos_ + 8 <= len_) {
                uint64_t raw;
                memcpy(&raw, data_ + pos_, 8);
                pos_ += 8;
                raw = ((uint64_t)ntohl(uint32_t(raw >> 32))) |
                      (((uint64_t)ntohl(uint32_t(raw & 0xffffffff))) << 32);
                memcpy(&v, &raw, 8);
            }
            result[key] = std::to_string(v);
        } else if (vm == AmfType::BOOLEAN) {
            bool v = readByte() != 0;
            result[key] = v ? "true" : "false";
        } else if (vm == AmfType::OBJECT) {
            result[key] = "[object]";
        } else if (vm == AmfType::NULL_VAL) {
            result[key] = "";
        } else {
            result[key] = "[unknown]";
        }
    }
    return result;
}

// ========== AmfWriter ==========

void AmfWriter::writeNumber(double v) {
    buf_.push_back(AmfType::NUMBER);
    // AMF number is 8-byte big-endian double.  Reverse bytes from LE host.
    uint8_t* src = (uint8_t*)&v;
    for (int i = 7; i >= 0; i--)
        buf_.push_back(src[i]);
}

void AmfWriter::writeBool(bool v) {
    buf_.push_back(AmfType::BOOLEAN);
    buf_.push_back(v ? 1 : 0);
}

void AmfWriter::writeString(const std::string& s) {
    if (s.size() > 0xffff) {
        buf_.push_back(0x0c);  // long string marker
        writeU32be(buf_, uint32_t(s.size()));
    } else {
        buf_.push_back(AmfType::STRING);  // 0x02
        writeU16be(buf_, uint16_t(s.size()));
    }
    buf_.insert(buf_.end(), s.begin(), s.end());
}

void AmfWriter::beginObject() {
    buf_.push_back(AmfType::OBJECT);
}

void AmfWriter::writeObjectKeyValue(const std::string& key, const std::string& val) {
    writeU16be(buf_, uint16_t(key.size()));
    buf_.insert(buf_.end(), key.begin(), key.end());
    writeString(val);
}

void AmfWriter::writeObjectKeyValue(const std::string& key, double val) {
    writeU16be(buf_, uint16_t(key.size()));
    buf_.insert(buf_.end(), key.begin(), key.end());
    writeNumber(val);
}

void AmfWriter::writeObjectKeyValueBool(const std::string& key, bool val) {
    writeU16be(buf_, uint16_t(key.size()));
    buf_.insert(buf_.end(), key.begin(), key.end());
    writeBool(val);
}

void AmfWriter::endObject() {
    // object terminator: 0x00 0x00 0x09
    buf_.push_back(0x00);
    buf_.push_back(0x00);
    buf_.push_back(0x09);
}

void AmfWriter::writeNull() {
    buf_.push_back(AmfType::NULL_VAL);
}
