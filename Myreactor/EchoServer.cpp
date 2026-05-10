#include "EchoServer.h"

EchoServer::EchoServer(const std::string &ip, const uint16_t port, int subthreadnum, int workthreadnum) : tcpserver_(ip, port, subthreadnum), threadpool_(workthreadnum, "WORK")
{
    tcpserver_.setnewconnectioncb(std::bind(&EchoServer::HandleNewConnection, this, std::placeholders::_1));
    tcpserver_.setcloseconnectioncb(std::bind(&EchoServer::HandleClose, this, std::placeholders::_1));
    tcpserver_.seterrorconnectioncb(std::bind(&EchoServer::Handleerror, this, std::placeholders::_1));
    tcpserver_.setonmessagecb(std::bind(&EchoServer::HandleMessage, this, std::placeholders::_1, std::placeholders::_2));
    tcpserver_.setsendcompletecb(std::bind(&EchoServer::HandleSendComplete, this, std::placeholders::_1));
    tcpserver_.setepolltimeoutcb(std::bind(&EchoServer::HandleTimeout, this, std::placeholders::_1));
}
EchoServer::~EchoServer()
{
}

void EchoServer::Start()
{
    tcpserver_.start();
}
void EchoServer::HandleNewConnection(spConnection conn)
{
    std::cout << "New Connection" << std::endl;
}

void EchoServer::HandleClose(spConnection conn)
{
    std::cout << "EchoServer conn close" << std::endl;
}
void EchoServer::Handleerror(spConnection conn)
{
    std::cout << "EchoServer conn error" << std::endl;
}
void EchoServer::HandleMessage(spConnection conn, std::string &message)
{
    if (threadpool_.size() == 0)
    {
        OnMessage(conn, message);
    }
    else
    {
        threadpool_.addtask(std::bind(&EchoServer::OnMessage, this, conn, message));
    }
}
void EchoServer::HandleSendComplete(spConnection conn)
{
    std::cout << "Message and complete" << std::endl;
}
void EchoServer::HandleTimeout(Eventloop *loop)
{
    std::cout << "EchoServer Timeout" << std::endl;
}
void EchoServer::OnMessage(spConnection conn, std::string &message)
{
    message = "reply:" + message;
    conn->send(message);
}