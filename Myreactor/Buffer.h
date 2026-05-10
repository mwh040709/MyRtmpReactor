#pragma once
#include <string>
#include <iostream>

class Buffer{
private:
    std::string buf_;
public:
    Buffer();
    ~Buffer();
    void append(const char *data,size_t size);
    size_t size();
    const char *data();
    void clear();
    void erase(size_t pos,size_t nn);
    void appendwithhead(const char *data,size_t size);
};