#pragma once
#include <functional>
#include "Socket.h"
#include "InetAddress.h"
#include "Channel.h"
#include "Eventloop.h"
#include "Connect.h"
class Acceptor{
private:
    Eventloop *loop_;
    Socket servsock_;
    Channel acceptorchannel_;
    std::function<void(std::unique_ptr<Socket>)> newconnectioncb_;
public:
    Acceptor(Eventloop *loop,const std::string &ip,const uint16_t port);
    ~Acceptor();
    void newconnection();
    void setnewconnectioncb(std::function<void(std::unique_ptr<Socket>)> fn);
};