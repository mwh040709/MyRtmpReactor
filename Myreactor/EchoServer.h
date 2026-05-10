#pragma once
#include "Tcpserver.h"
#include "Eventloop.h"
#include "Connect.h"
#include "ThreadPool.h"
class ThreadPool;
class EchoServer{
private:
    Tcpserver tcpserver_;
    ThreadPool threadpool_;
public:
    EchoServer(const std::string &ip,const uint16_t port,int subthreadnum=3,int workthreadnum=5);
    ~EchoServer();
    void Start(); 
    void HandleNewConnection(spConnection conn);
    void HandleClose(spConnection conn);
    void Handleerror(spConnection conn);
    void HandleMessage(spConnection conn,std::string& message);
    void HandleSendComplete(spConnection conn);
    void HandleTimeout(Eventloop *loop);
    void OnMessage(spConnection conn,std::string &message);
};
