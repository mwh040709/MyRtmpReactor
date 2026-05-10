#pragma once
#include "Socket.h"
#include "Eventloop.h"
#include "Channel.h"
#include "Acceptor.h"
#include "Connect.h"
#include "ThreadPool.h"
#include <map>
class Acceptor;
class Connection;
class ThreadPool;
class Tcpserver{
private:
    std::unique_ptr<Eventloop> mainloop_;
    std::vector<std::unique_ptr<Eventloop>> subloop_;
    int threadnum_;
    ThreadPool threadpool_;
    Acceptor acceptor_;
    std::map<int,spConnection> conns_;
    std::function<void(spConnection)> newconnectioncb_;
    std::function<void(spConnection)> closeconnectioncb_;
    std::function<void(spConnection)> errorconnectioncb_;
    std::function<void(spConnection,std::string &message)> onmessagecb_;
    std::function<void(spConnection)> sendcompletecb_;
    std::function<void(Eventloop *)> epolltimeoutcb_;

public:
    Tcpserver(const std::string &ip,const u_int16_t port,int threadnum=3);
    ~Tcpserver();
    void start();
    void newconnection(std::unique_ptr<Socket>clientsock);
    void closeconnection(spConnection conn);
    void errorconnection(spConnection conn);
    void onmessage(spConnection conn,std::string& message);
    void sendcomplete(spConnection conn);
    void epolltimeout(Eventloop *loop);
    void setnewconnectioncb(std::function<void(spConnection)> fn);
    void setcloseconnectioncb(std::function<void(spConnection)> fn);
    void seterrorconnectioncb(std::function<void(spConnection)> fn);
    void setonmessagecb(std::function<void(spConnection,std::string &message)> fn);
    void setsendcompletecb(std::function<void(spConnection)> fn);
    void setepolltimeoutcb(std::function<void(Eventloop *)> fn); 
};