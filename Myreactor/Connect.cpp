#include "Connect.h"


Connection::Connection(Eventloop *loop,std::unique_ptr<Socket> clientsock):
    loop_(loop),clientsock_(std::move(clientsock)),disconnect_(false),clientchannel_(new Channel(loop_,clientsock_->fd()))
{
    clientchannel_->setreadcallback(std::bind(&Connection::onmessage,this));
    clientchannel_->setclosecallback(std::bind(&Connection::closecallback,this));
    clientchannel_->seterrorcallback(std::bind(&Connection::errorcallback,this));
    clientchannel_->setwritecallback(std::bind(&Connection::writecallback,this));
    clientchannel_->useet();
    clientchannel_->enablereading();
}
Connection::~Connection(){
    //delete clientchannel_;
    //delete clientsock_;
}
int Connection::fd()const{
    return clientsock_->fd();
}
std::string Connection::ip()const{
    return clientsock_->ip();
}
uint16_t Connection::port()const{
    return clientsock_->port();
}

void Connection::closecallback(){
    disconnect_=true;
    clientchannel_->remove();
    if (closecallback_) closecallback_(shared_from_this());
}

void Connection::errorcallback(){
    disconnect_=true;
    clientchannel_->remove();
    if (errorcallback_) errorcallback_(shared_from_this());
}

void Connection::setclosecallback(std::function<void(spConnection)> fn){
    closecallback_=fn;
}

void Connection::seterrorcallback(std::function<void(spConnection)> fn){
    errorcallback_=fn;
}

void Connection::onmessage()
{
    char buffer[1024];
    while (true)
    {
        bzero(&buffer, sizeof(buffer));
        ssize_t nread = read(fd(), buffer, sizeof(buffer));
        if (nread > 0)
        {
            inputbuffer_.append(buffer,nread);
        }
        else if (nread == -1 && errno == EINTR)
        {
            continue;
        }
        else if (nread == -1 && ((errno == EAGAIN) || (errno == EWOULDBLOCK)))//全部数据读取完成
        {
            //printf("recv(eventfd=%d):%s\n", fd(), inputbuffer_.data());
            while(true){
                int len;
                memcpy(&len,inputbuffer_.data(),4);
                if(inputbuffer_.size()<len+4)break;
                std::string message(inputbuffer_.data()+4,len);
                inputbuffer_.erase(0,len+4);
                printf("message (eventfd=%d):%s\n",fd(),message.c_str());
                if (onmessagecallback_) onmessagecallback_(shared_from_this(),message);
            }
            break;
        }
        else if (nread == 0)
        {
            closecallback();
            break;
        }
    }
}
void Connection::setonmessagecallback(std::function<void(spConnection,std::string&)> fn){
    onmessagecallback_=fn;
}


void Connection::send(const std::string &message){

    if(disconnect_==true){
        printf("连接已断开\n");
        return;
    }
    if(loop_->isinloopthread()){
        sendinloop(message);
    }else{
        printf("send()不在事件循环的进程中\n");
        loop_->queueinloop(std::bind(&Connection::sendinloop,this,message));
    }
}

void Connection::sendinloop(const std::string &message){
    outputbuffer_.appendwithhead(message.data(),message.size());
    clientchannel_->enablewriting();
}

void Connection::writecallback(){
    int writen=::send(fd(),outputbuffer_.data(),outputbuffer_.size(),0);
    if(writen>0){
        outputbuffer_.erase(0,writen);
    }
    if(outputbuffer_.size()==0){
        clientchannel_->disablewriting();
        if (sendcompletecallback_) sendcompletecallback_(shared_from_this());
    }
}


void Connection::setsendcompletecallback(std::function<void(spConnection)> fn){
    sendcompletecallback_=fn;
}