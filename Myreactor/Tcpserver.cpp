#include "Tcpserver.h"

Tcpserver::Tcpserver(const std::string &ip, const u_int16_t port,int threadnum):
    threadnum_(threadnum),mainloop_(new Eventloop),acceptor_(mainloop_.get(),ip,port),threadpool_(threadnum_,"IO")
{
    //mainloop_=new Eventloop;
    mainloop_->setepolltimeoutcallback(std::bind(&Tcpserver::epolltimeout,this,std::placeholders::_1));
    //acceptor_ = new Acceptor(mainloop_.get(), ip, port);
    acceptor_.setnewconnectioncb(std::bind(&Tcpserver::newconnection, this, std::placeholders::_1));
    //threadpool_=new ThreadPool(threadnum_,"IO");
    for(int i=0;i<threadnum;i++){
        subloop_.emplace_back(new Eventloop);
        subloop_[i]->setepolltimeoutcallback(std::bind(&Tcpserver::epolltimeout,this,std::placeholders::_1));
        threadpool_.addtask(std::bind(&Eventloop::run,subloop_[i].get()));
    }
}
Tcpserver::~Tcpserver()
{
    //delete mainloop_;
    //delete acceptor_;
    // for(auto &it:subloop_){
    //     delete it;
    // }
    //delete threadpool_;
}
void Tcpserver::start()
{
    mainloop_->run();
}

void Tcpserver::newconnection(std::unique_ptr<Socket>clisocket)
{
    spConnection conn ( new Connection(subloop_[clisocket->fd()%threadnum_].get(), std::move(clisocket)));
    conn->setclosecallback(std::bind(&Tcpserver::closeconnection, this, std::placeholders::_1));
    conn->seterrorcallback(std::bind(&Tcpserver::errorconnection, this, std::placeholders::_1));
    conn->setonmessagecallback(std::bind(&Tcpserver::onmessage,this,std::placeholders::_1,std::placeholders::_2));
    conn->setsendcompletecallback(std::bind(&Tcpserver::sendcomplete,this,std::placeholders::_1));
    conns_[conn->fd()] = conn;
    newconnectioncb_(conn);
}

void Tcpserver::closeconnection(spConnection conn)
{
    closeconnectioncb_(conn);
    conns_.erase(conn->fd());
}
void Tcpserver::errorconnection(spConnection conn)
{
    errorconnectioncb_(conn);
    conns_.erase(conn->fd());
}
void Tcpserver::onmessage(spConnection conn, std::string& message)
{
    onmessagecb_(conn,message);
}


void Tcpserver::sendcomplete(spConnection conn){
    sendcompletecb_(conn);
}
void Tcpserver::epolltimeout(Eventloop *loop){
    epolltimeoutcb_(loop);
}
void Tcpserver::setnewconnectioncb(std::function<void(spConnection)> fn){
    newconnectioncb_=fn;
}
void Tcpserver::setcloseconnectioncb(std::function<void(spConnection)> fn){
    closeconnectioncb_=fn;
}
void Tcpserver::seterrorconnectioncb(std::function<void(spConnection)> fn){
    errorconnectioncb_=fn;
}
void Tcpserver::setonmessagecb(std::function<void(spConnection,std::string &message)> fn){
    onmessagecb_=fn;
}
void Tcpserver::setsendcompletecb(std::function<void(spConnection)> fn){
    sendcompletecb_=fn;
}
void Tcpserver::setepolltimeoutcb(std::function<void(Eventloop *)> fn){
    epolltimeoutcb_=fn;
} 