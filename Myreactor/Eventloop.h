#pragma once
#include "Epoll.h"
#include <functional>
#include <memory>
#include <unistd.h>
#include <sys/syscall.h>
#include <queue>
#include <mutex>
#include <sys/eventfd.h>
class Epoll;
class Channel;
class Eventloop
{
private:
    std::unique_ptr<Epoll> ep_;
    std::function<void(Eventloop *)> epolltimeoutcallback_; 
    pid_t threadid_;
    std::queue<std::function<void()>> taskqueue_;
    std::mutex mutex_;
    int wakeupfd_;
    std::unique_ptr<Channel> wakechannel_;
public:
    Eventloop();
    ~Eventloop();
    Epoll* ep();
    void run();
    void setepolltimeoutcallback(std::function<void(Eventloop *)> fn);
    void removechannel(Channel *conn);
    bool isinloopthread();
    void queueinloop(std::function<void()> fn);
    void wakeup();
    void handlewakeup();
};