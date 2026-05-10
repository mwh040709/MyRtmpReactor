//行为层封装
#pragma once
#include <sys/epoll.h>
#include "Epoll.h"
#include "Socket.h"
#include <functional>
#include "Eventloop.h"
class Epoll;
class Socket;
class Eventloop;
class Channel{
private:
    int fd_=-1;
    Eventloop *loop_=nullptr;
    uint32_t events_=0;
    uint32_t revents_=0;
    bool inepoll_=false;
    std::function<void()> readcallback_;
    std::function<void()> closecallback_;
    std::function<void()> errorcallback_;
    std::function<void()> writecallback_;
public:
    Channel(Eventloop *loop,int fd);
    ~Channel();
    int fd();//返回Channel的fd
    void useet();//设置边缘触发啊
    void setinepoll();
    void enablereading();
    void disablereading();
    void enablewriting();
    void disablewriting();
    void setrevents(uint32_t ev);
    bool inepoll();
    uint32_t events();
    uint32_t revents();
    void handleevent();
    void setreadcallback(std::function<void()> fn);
    void setclosecallback(std::function<void()> fn);
    void seterrorcallback(std::function<void()> fn);
    void setwritecallback(std::function<void()> fn);
    void disable();
    void remove();
};