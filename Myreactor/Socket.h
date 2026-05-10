#pragma once
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/types.h>          
#include <arpa/inet.h>
#include <sys/fcntl.h>
#include <sys/epoll.h>
#include <netinet/tcp.h>
#include "InetAddress.h"
#include <cstring>
int getnonblock();
class Socket{
private:
    const int fd_;
    std::string ip_;
    uint16_t port_;
public:
    Socket(int fd);
    ~Socket();

    int fd()const;
    std::string ip()const;
    uint16_t port()const;
    void settcpnodelay(bool on);
    void setreuseaddr(bool on);
    void setreuseport(bool on);
    void setkeepalive(bool on);
    void bind(const InetAddress& servaddr);
    void listen(int nn);
    int accept(InetAddress& clientaddr);
    void setipport(const std::string &ip,uint16_t port);
};