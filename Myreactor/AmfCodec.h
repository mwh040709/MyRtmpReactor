#pragma once
#include <string>
#include <map>
#include <vector>
#include <cstdint>
#include <cstring>

// AMF0 type markers
namespace AmfType {
    const uint8_t NUMBER    = 0x00;
    const uint8_t BOOLEAN   = 0x01;
    const uint8_t STRING    = 0x02;
    const uint8_t OBJECT    = 0x03;
    const uint8_t NULL_VAL  = 0x05;
    const uint8_t ECMA_ARRAY = 0x08;
    const uint8_t STRICT_ARRAY = 0x0a;
}

class AmfReader {
public:
    AmfReader(const uint8_t* data, size_t len)
        : data_(data), pos_(0), len_(len) {}

    uint8_t readByte();
    uint8_t peekType() const;
    double  readNumber();
    bool    readBool();
    std::string readString();
    void    readNull();
    std::map<std::string, std::string> readKeyValueObject();
    size_t  remaining() const { return pos_ < len_ ? len_ - pos_ : 0; }

    size_t  tell() const { return pos_; }
    bool    eof() const { return pos_ >= len_; }

private:
    const uint8_t* data_;
    size_t pos_;
    size_t len_;
};

class AmfWriter {
public:
    void writeNumber(double v);
    void writeBool(bool v);
    void writeString(const std::string& s);
    void beginObject();
    void writeObjectKeyValue(const std::string& key, const std::string& val);
    void writeObjectKeyValue(const std::string& key, double val);
    void writeObjectKeyValueBool(const std::string& key, bool val);
    void endObject();
    void writeNull();

    const std::vector<uint8_t>& data() const { return buf_; }
    size_t size() const { return buf_.size(); }

private:
    std::vector<uint8_t> buf_;
};
