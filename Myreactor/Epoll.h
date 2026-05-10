#pragma once
#include<stdio.h>
#include<unistd.h>
#include<stdlib.h>
#include<sys/epoll.h>
#include<vector>
#include<strings.h>  
#include<string.h>
#include<errno.h>
#include "Channel.h"
class Channel;
class Epoll{
private:
    int epollfd_=-1;
    static const int Maxn = 100;
    epoll_event events_[Maxn];
public:
    Epoll();
    ~Epoll();   
    int fd();
    void addfd(int fd,uint32_t op);
    void updatechannel(Channel *ch);
    void removechannel(Channel *ch);
    std::vector<Channel *> loop(int timeout=-1);
};