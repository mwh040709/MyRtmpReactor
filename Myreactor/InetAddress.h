#pragma once
#include <arpa/inet.h>
#include <netinet/in.h>
#include <string>

class InetAddress
{
private:
    struct sockaddr_in addr_;

public:
    InetAddress();
    InetAddress(const std::string &ip, u_int16_t port);
    InetAddress(const sockaddr_in addr);
    ~InetAddress();

    void setaddr(sockaddr_in addr);
    const char *ip() const;
    u_int16_t port() const;
    const sockaddr *addr() const;
};