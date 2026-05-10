#include "Acceptor.h"

Acceptor::Acceptor(Eventloop *loop,const std::string &ip,const uint16_t port):loop_(loop),servsock_(getnonblock()), acceptorchannel_(loop_,servsock_.fd())
{
    //servsock_ = new Socket(getnonblock());
    servsock_.setkeepalive(true);
    servsock_.setreuseaddr(true);
    servsock_.setreuseport(true);
    servsock_.settcpnodelay(true);
    InetAddress servaddr(ip,port);
    servsock_.bind(servaddr);
    servsock_.listen(128);
    //acceptorchannel_ = new Channel(loop_,servsock_.fd());
    acceptorchannel_.enablereading();
    acceptorchannel_.setreadcallback(std::bind(&Acceptor::newconnection,this));
}

Acceptor::~Acceptor(){
    
}
void Acceptor::newconnection()
{
    InetAddress clientaddr;
    std::unique_ptr<Socket> clisocket(new Socket(servsock_.accept(clientaddr)));
    clisocket->setipport(clientaddr.ip(),clientaddr.port());
    newconnectioncb_(std::move(clisocket));
}

void Acceptor::setnewconnectioncb(std::function<void(std::unique_ptr<Socket>)> fn){
    newconnectioncb_=fn;
}