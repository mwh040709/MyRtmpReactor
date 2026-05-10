#pragma once
#include <functional>
#include "Socket.h"
#include "InetAddress.h"
#include "Channel.h"
#include "Eventloop.h"
#include "Buffer.h"
#include <atomic>
#include <memory>
#include <sys/syscall.h>
class Connection;
using spConnection = std::shared_ptr<Connection>;
class Eventloop;
class Socket;
class Channel;
class Buffer;
class Connection:public std::enable_shared_from_this<Connection>
{
private:
    Eventloop *loop_;
    std::unique_ptr<Socket> clientsock_;
    std::unique_ptr<Channel> clientchannel_;
    std::atomic_bool disconnect_;
    std::function<void(spConnection)> closecallback_;
    std::function<void(spConnection)> errorcallback_;
    std::function<void(spConnection,std::string&)> onmessagecallback_;
    std::function<void(spConnection)> sendcompletecallback_;
    Buffer inputbuffer_;
    Buffer outputbuffer_;
public:
    Connection(Eventloop *loop,std::unique_ptr<Socket> clientsock);
    ~Connection();
    int fd()const;
    std::string ip()const;
    uint16_t port()const;
    void closecallback();
    void errorcallback();
    void writecallback();
    void setclosecallback(std::function<void(spConnection)> fn);
    void seterrorcallback(std::function<void(spConnection)> fn);
    void setonmessagecallback(std::function<void(spConnection,std::string&)> fn);
    void setsendcompletecallback(std::function<void(spConnection)> fn);
    void onmessage();
    void send(const std::string &message);
    void sendinloop(const std::string &message);
};